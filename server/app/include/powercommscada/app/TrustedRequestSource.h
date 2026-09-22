#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QSet>
#include <QString>

namespace powercommscada::app {

enum class TrustedSourceMode
{
    DirectPeer,
    TrustedProxySingleHop,
};

struct TrustedSourcePolicy
{
    TrustedSourceMode mode = TrustedSourceMode::DirectPeer;
    /// 只允许规范化后的 IP 字面量，不接受主机名或 CIDR 猜测。
    QSet<QString> trustedProxyAddresses;
    QString clientAddressHeader = QStringLiteral("x-forwarded-for");
};

enum class TrustedSourceError
{
    None,
    PeerAddressMissing,
    PeerAddressInvalid,
    UntrustedProxy,
    ForwardedAddressMissing,
    ForwardedAddressAmbiguous,
    ForwardedAddressInvalid,
    PolicyInvalid,
};

struct TrustedSourceResult
{
    QString sourceKey;
    TrustedSourceError error = TrustedSourceError::None;

    bool succeeded() const
    {
        return error == TrustedSourceError::None && !sourceKey.isEmpty();
    }
};

class TrustedRequestSource
{
public:
    explicit TrustedRequestSource(TrustedSourcePolicy policy = {});

    TrustedSourceResult resolve(const transport::HttpRequest &request) const;

private:
    static QString canonicalAddress(QStringView address);
    bool policyIsValid() const;

    TrustedSourcePolicy m_policy;
    QSet<QString> m_canonicalTrustedProxies;
};

}  // namespace powercommscada::app
