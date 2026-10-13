#pragma once

#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QByteArray>
#include <QVector>

namespace powercommscada::project {

enum class AuthorizationPackageImportMode
{
    SameIdentityDomainRestore,
    CrossDomainImport,
    Clone,
};

struct AuthorizationPackageRecord
{
    QVector<identity::RoleDefinition> roles;
    QVector<identity::SubjectRoleScopeBinding> bindings;
};

class AuthorizationPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 2;

    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const AuthorizationPackageRecord &record,
                             QString *error = nullptr);
    static bool decode(QByteArrayView payload, AuthorizationPackageImportMode mode,
                       const ReferenceRewriteMap &rewrites,
                       AuthorizationPackageRecord *record,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
