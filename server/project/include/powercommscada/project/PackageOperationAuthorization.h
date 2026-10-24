#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include <QByteArray>
#include <QDateTime>
#include <QSet>
#include <QVector>
#include <QByteArrayView>
#include <atomic>
#include <functional>

namespace powercommscada::identity { class IIdentityRepository; class ISessionRepository; struct LoginIdentityRecord; struct SessionRecord; }

namespace powercommscada::project {

enum class InstancePackageOperation { Unknown, BackupExport, BackupRestore };
enum class PackageAuthorizationStage { Create, Validate, Capture, Commit, Query, Download };
struct InstanceGrant {
    QString grantId, instanceId, subjectId;
    QSet<QString> permissions;
    quint64 authzVersion = 0;
    QDateTime validFromUtc, validUntilUtc;
    bool enabled = false;
};
struct InstanceGrantConfiguration {
    quint32 schemaVersion = 1;
    QString instanceId;
    QVector<InstanceGrant> grants;
};
class InstanceGrantConfigurationCodec final {
public:
    static constexpr qsizetype MaximumBytes = 256 * 1024;
    static constexpr qsizetype MaximumGrants = 128;
    static QByteArray encode(const InstanceGrantConfiguration &);
    static bool decode(QByteArrayView, InstanceGrantConfiguration *, QString *error = nullptr);
};
// Actor identity is derived by the authenticated server, never by package data
// or a client-provided approved flag. A fresh subject reader must verify the
// actual session and current account/version for each call.
struct PackageOperationActor { QString subjectId, sessionId; quint64 authzVersion = 0; };
enum class PackageSubjectKind { Unknown, HumanUser, SystemSubject, ForwardNode };
struct CurrentPackageSubject {
    PackageOperationActor actor;
    PackageSubjectKind kind = PackageSubjectKind::Unknown;
    bool enabled = false, sessionValid = false;
    bool passwordChangeRequired = true, sensitiveActionsAllowed = false;
    QDateTime sessionExpiresAtUtc;
};
struct CurrentInstancePackageAuthorization {
    QString instanceId;
    CurrentPackageSubject subject;
    QVector<InstanceGrant> grants;
};
class IInstancePackageAuthorizationProvider {
public:
    virtual ~IInstancePackageAuthorizationProvider() = default;
    virtual persistence::DbResult<CurrentInstancePackageAuthorization> readCurrent(
        QStringView instanceId, const PackageOperationActor &) = 0;
};
// Both callbacks read current authoritative data. The deployment reader is
// wired to a protected, operator-selected source, not an uploaded artifact or
// request path. This class caches neither grants nor an authentication result.
class DeploymentInstanceGrantProvider final : public IInstancePackageAuthorizationProvider {
public:
    using SubjectReader = std::function<persistence::DbResult<CurrentPackageSubject>(const PackageOperationActor &)>;
    using ProtectedConfigurationReader = std::function<persistence::DbResult<QByteArray>()>;
    DeploymentInstanceGrantProvider(QString instanceId, SubjectReader, ProtectedConfigurationReader);
    // Fixed deployment path, chosen by the composition root. UNIX only:
    // every read verifies the open file and all parent directories without
    // following links. Other platforms reject until an ACL adapter is supplied.
    static ProtectedConfigurationReader protectedFileReader(QString deploymentOwnedPath);
    // Execute on the thread owning both repositories. Revalidates the current
    // human account, issued session/version and password-change restriction.
    static SubjectReader humanSessionReader(identity::IIdentityRepository &,
        identity::ISessionRepository &, std::function<QDateTime()> clock = {});
    // Same pure current-human/session policy for transaction-bound adapters;
    // this neither reads a grant nor produces a reusable authorization permit.
    static persistence::DbResult<CurrentPackageSubject> humanSessionSubject(
        const PackageOperationActor &,const identity::LoginIdentityRecord &,
        const identity::SessionRecord &,const QDateTime &nowUtc);
    persistence::DbResult<CurrentInstancePackageAuthorization> readCurrent(
        QStringView instanceId, const PackageOperationActor &) override;
private:
    QString m_instanceId;
    SubjectReader m_subject;
    ProtectedConfigurationReader m_configuration;
};
class PackageCancellationToken final {
public:
    void cancel() noexcept { m_cancelled.store(true, std::memory_order_release); }
    bool cancelled() const noexcept { return m_cancelled.load(std::memory_order_acquire); }
private:
    std::atomic_bool m_cancelled{false};
};
struct PackageOperationAuthorizationRequest {
    QString instanceId;
    PackageOperationActor actor;
    InstancePackageOperation operation = InstancePackageOperation::Unknown;
    PackageAuthorizationStage stage = PackageAuthorizationStage::Create;
    // Optional immutable server-side task ownership restricts access further.
    // Ownership is never a substitute for current instance permissions.
    QString taskOwnerSubjectId;
};
struct PackageOperationAuthorizationReceipt {
    QString instanceId, subjectId, grantId;
    quint64 authzVersion = 0;
    InstancePackageOperation operation = InstancePackageOperation::Unknown;
    PackageAuthorizationStage stage = PackageAuthorizationStage::Create;
    QDateTime authorizedAtUtc;
};
class PackageOperationAuthorization final {
public:
    using Clock = std::function<QDateTime()>;
    explicit PackageOperationAuthorization(IInstancePackageAuthorizationProvider &, Clock = {});
    // A receipt is audit evidence for this check, never a reusable permit.
    persistence::DbResult<PackageOperationAuthorizationReceipt> authorize(
        const PackageOperationAuthorizationRequest &, const PackageCancellationToken * = nullptr) const;
    static QSet<QString> requiredPermissions(InstancePackageOperation);
private:
    IInstancePackageAuthorizationProvider &m_provider;
    Clock m_clock;
};
}
