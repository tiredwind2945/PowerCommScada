#include "powercommscada/app/TrustedRequestSource.h"

#include <QHostAddress>
#include <QRegularExpression>

#include <utility>

namespace powercommscada::app {

TrustedRequestSource::TrustedRequestSource(TrustedSourcePolicy policy)
    : m_policy(std::move(policy))
{
    for (const QString &address : std::as_const(m_policy.trustedProxyAddresses)) {
        const QString canonical = canonicalAddress(address);
        if (!canonical.isEmpty())
            m_canonicalTrustedProxies.insert(canonical);
    }
}

TrustedSourceResult TrustedRequestSource::resolve(
    const transport::HttpRequest &request) const
{
    if (!policyIsValid())
        return {{}, TrustedSourceError::PolicyInvalid};
    if (request.peerAddress.trimmed().isEmpty())
        return {{}, TrustedSourceError::PeerAddressMissing};

    const QString peer = canonicalAddress(request.peerAddress);
    if (peer.isEmpty())
        return {{}, TrustedSourceError::PeerAddressInvalid};
    if (m_policy.mode == TrustedSourceMode::DirectPeer)
        return {QStringLiteral("ip:%1").arg(peer), TrustedSourceError::None};

    if (!m_canonicalTrustedProxies.contains(peer))
        return {{}, TrustedSourceError::UntrustedProxy};
    const QString forwarded = request.headers.value(
        m_policy.clientAddressHeader.toLower()).trimmed();
    if (forwarded.isEmpty())
        return {{}, TrustedSourceError::ForwardedAddressMissing};
    if (forwarded.contains(u','))
        return {{}, TrustedSourceError::ForwardedAddressAmbiguous};
    const QString client = canonicalAddress(forwarded);
    if (client.isEmpty())
        return {{}, TrustedSourceError::ForwardedAddressInvalid};
    return {QStringLiteral("ip:%1").arg(client), TrustedSourceError::None};
}

QString TrustedRequestSource::canonicalAddress(QStringView address)
{
    QString candidate = address.trimmed().toString();
    if (candidate.startsWith(u'[') && candidate.endsWith(u']'))
        candidate = candidate.mid(1, candidate.size() - 2);
    QHostAddress parsed;
    if (!parsed.setAddress(candidate))
        return {};
    parsed.setScopeId({});
    return parsed.toString().toLower();
}

bool TrustedRequestSource::policyIsValid() const
{
    static const QRegularExpression headerPattern(
        QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    if (!headerPattern.match(m_policy.clientAddressHeader.toLower()).hasMatch())
        return false;
    if (m_policy.mode == TrustedSourceMode::DirectPeer)
        return true;
    return !m_policy.trustedProxyAddresses.isEmpty()
           && m_canonicalTrustedProxies.size()
                  == m_policy.trustedProxyAddresses.size();
}

}  // namespace powercommscada::app
