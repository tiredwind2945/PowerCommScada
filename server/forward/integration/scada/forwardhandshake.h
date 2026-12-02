#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QHash>
#include <QSet>
#include <QString>

namespace PowerCommForwarder::Scada {

enum class ForwardMode { Independent, Managed };

// A declaration only. Machine identity and mode do not authenticate the peer.
struct ForwardHello
{
    QString nodeId;
    QString instanceId;
    QString machineIdentityId;
    ForwardMode mode = ForwardMode::Independent;
    QString appliedConfigRevision;
    QSet<QString> capabilities;
    int maxBatchBytes = 0;
    QSet<QString> supportedValueKinds;
    QSet<QString> sourceProtocols;
};

struct ForwardWelcome
{
    QString nodeId;
    QString instanceId;
    quint64 sessionEpoch = 0;
    int maxBatchBytes = 0;
    // Empty revision means this project is not allowed to send point data.
    QHash<QString, QString> expectedConfigRevisions;
    QSet<QString> negotiatedCapabilities;
};

class ForwardHandshakeCodec final
{
public:
    static constexpr qsizetype MaximumHelloBytes = 16 * 1024;
    static constexpr qsizetype MaximumWelcomeBytes = 256 * 1024;
    static constexpr int MaximumBatchBytes = 1024 * 1024;
    static constexpr qsizetype MaximumCapabilities = 32;
    static void fitManagedCapabilityBudget(ForwardHello &hello);

    static bool encodeHello(const ForwardHello &hello, QByteArray *payload,
                            QString *error = nullptr);
    static bool decodeWelcome(QByteArrayView payload, ForwardWelcome *welcome,
                              QString *error = nullptr);
    static bool matchesHello(const ForwardHello &hello,
                             const ForwardWelcome &welcome);
};

} // namespace PowerCommForwarder::Scada
