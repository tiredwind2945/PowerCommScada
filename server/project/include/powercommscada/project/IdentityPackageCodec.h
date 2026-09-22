#pragma once

#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QByteArray>

#include <optional>

namespace powercommscada::project {

enum class IdentityPackageExportMode
{
    /// 只能放入已授权、已加密的完整工程/备份载荷。
    EncryptedSensitive,
    SanitizedTemplate,
};

enum class IdentityPackageImportMode
{
    SameIdentityDomainRestore,
    CrossDomainImport,
    Clone,
};

struct IdentityPackageRecord
{
    identity::UserAccount user;
    std::optional<identity::StoredPasswordHash> password;
};

class IdentityPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 1;

    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const IdentityPackageRecord &record,
                             IdentityPackageExportMode mode,
                             QString *error = nullptr);
    static bool decode(QByteArrayView payload, IdentityPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       IdentityPackageRecord *record, QString *error = nullptr);
};

}  // namespace powercommscada::project
