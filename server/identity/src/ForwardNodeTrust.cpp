#include "powercommscada/identity/ForwardNodeTrust.h"

namespace powercommscada::identity {
ForwardNodeTrustService::ForwardNodeTrustService(IForwardNodeTrustRepository &repository,
    AuthorizationMutationFence fence, std::function<bool()> authorize)
    : m_repository(repository), m_fence(std::move(fence)), m_authorize(std::move(authorize)) {}

persistence::DbResult<ForwardNodeCredential> ForwardNodeTrustService::replace(const ForwardNodeMutation &mutation)
{
    using R = persistence::DbResult<ForwardNodeCredential>;
    const auto denied = [] { return R::failure({persistence::DbErrorCode::PermissionDenied,
        QStringLiteral("节点凭据变更未获得授权或安全门禁不可用"), QStringLiteral("FORWARD_NODE_TRUST_DENIED"), false}); };
    if (!m_fence || !m_authorize || !m_authorize()) return denied();
    const auto lease = m_fence();
    if (!lease || !m_authorize()) return denied();
    return m_repository.replace(mutation);
}
} // namespace powercommscada::identity
