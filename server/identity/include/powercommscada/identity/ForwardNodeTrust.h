#pragma once

#include "powercommscada/identity/AuthorizationMutationFence.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QDateTime>
#include <QVector>
#include <functional>
#include <optional>

namespace powercommscada::identity {
struct ForwardNodeProjectGrant { QString projectId; bool enabled = false; quint64 rowVersion = 0; };
struct ForwardNodeCredential {
    QString nodeId, machineIdentityId, certificateSha256;
    bool enabled = false, managed = false;
    quint64 rowVersion = 0, authzVersion = 0;
    QDateTime createdAtUtc, updatedAtUtc;
    QVector<ForwardNodeProjectGrant> grants;
};
struct ForwardNodeMutation {
    ForwardNodeCredential desired;
    quint64 expectedRowVersion = 0;
    QString actorId;
    audit::AuditContext auditContext;
};
class IForwardNodeTrustRepository {
public:
    virtual ~IForwardNodeTrustRepository() = default;
    virtual persistence::DbResult<std::optional<ForwardNodeCredential>> find(QStringView nodeId) = 0;
    virtual persistence::DbResult<ForwardNodeCredential> replace(const ForwardNodeMutation &) = 0;
};
/// Internal entry point. Caller supplies a server-derived authorization callback and the
/// shared mutation fence; neither a TLS peer nor an HTTP body can grant this authority.
class ForwardNodeTrustService {
public:
    ForwardNodeTrustService(IForwardNodeTrustRepository &repository, AuthorizationMutationFence fence,
                            std::function<bool()> authorize);
    persistence::DbResult<ForwardNodeCredential> replace(const ForwardNodeMutation &mutation);
private:
    IForwardNodeTrustRepository &m_repository;
    AuthorizationMutationFence m_fence;
    std::function<bool()> m_authorize;
};
} // namespace powercommscada::identity
