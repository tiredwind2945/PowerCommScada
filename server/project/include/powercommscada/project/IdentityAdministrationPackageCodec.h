#pragma once

#include "powercommscada/identity/IdentityAdministration.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <optional>

namespace powercommscada::project {

/// Ordinary imports always disable systems and require new trust review.
enum class SystemSubjectPackageImportMode { ProjectImport, CrossDomainImport, Clone, SameIdentityDomainBackupRestore };

class SystemSubjectPackageCodec {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const identity::SystemSubject &record, QString *error = nullptr);
    static bool decode(QByteArrayView bytes, SystemSubjectPackageImportMode mode,
        const ReferenceRewriteMap &rewrites, identity::SystemSubject *record,
        QString *error = nullptr);
};

struct IdentityDirectoryPackageRecord {
    QString projectId;
    QStringList userIds;
    QStringList roleIds;
};

/// Membership includes accounts and roles with no currently enabled bindings.
class IdentityDirectoryPackageCodec {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const IdentityDirectoryPackageRecord &record, QString *error = nullptr);
    static bool decode(QByteArrayView bytes, bool rewriteReferences,
        const ReferenceRewriteMap &rewrites, IdentityDirectoryPackageRecord *record,
        QString *error = nullptr);
};

struct IdentityAuditPackageRecord {
    /// Immutable stable identity, distinct from the installation's decimal audit sequence.
    QString stableId;
    identity::IdentityAuditRecord record;
};

/// Only complete backups retain audit history; ordinary imports validate and discard it.
class IdentityAuditPackageCodec {
public:
    static constexpr quint32 SchemaVersion = 2;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const IdentityAuditPackageRecord &record, QString *error = nullptr);
    static bool decode(QByteArrayView bytes, ProjectPackageImportMode mode,
        std::optional<IdentityAuditPackageRecord> *record, QString *error = nullptr);
};

} // namespace powercommscada::project
