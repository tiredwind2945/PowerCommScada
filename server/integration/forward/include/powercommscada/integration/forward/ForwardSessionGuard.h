#pragma once

#include "powercommscada/integration/forward/ForwardHello.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/PointSnapshotCursor.h"
#include "powercommscada/integration/forward/PointUpdateBatch.h"

#include <QByteArray>
#include <QHash>

namespace powercommscada::integration::forward_ {

// Optional v1 extensions implemented by this protocol adapter. Enabling them
// also requires an explicitly assembled host and the peer's declaration.
const QSet<QString> &knownOptionalForwardCapabilities();

/// SCADA 权威授权范围与期望配置版本。空修订表示尚不可接收该工程的数据。
struct ForwardWelcome
{
    QString nodeId;
    QString instanceId;
    quint64 sessionEpoch = 0;
    int maxBatchBytes = 0;
    QHash<QString, QString> expectedConfigRevisions;
    QSet<QString> negotiatedCapabilities;
};

class ForwardWelcomeCodec
{
public:
    static constexpr qsizetype MaximumProjects = 1024;
    static constexpr qsizetype MaximumPayloadBytes = 256 * 1024;

    static bool encode(const ForwardWelcome &welcome, QByteArray *payload,
                       QString *error = nullptr);
};

/// 与一条经认证的传输连接同生命周期。配置版本来自 SCADA 可信状态，
/// sessionEpoch 由外部会话管理器分配；关闭或重连必须清除本对象。
/// 输入须先经对应 Codec 解码；本对象只检查会话、范围、版本和容量，
/// 完整快照安装、序号闸门和点位绑定归属还须由后续链路验证。
class ForwardSessionGuard
{
public:
    bool open(const ForwardHello &hello,
              QStringView authenticatedMachineIdentityId,
              const std::optional<RegisteredForwardNode> &registration,
              const QSet<QString> &requiredCapabilities,
              const QSet<QString> &requiredValueKinds,
              const QSet<QString> &requiredSourceProtocols,
              const QHash<QString, QString> &trustedConfigRevisions,
              quint64 sessionEpoch,
              const QSet<QString> &supportedOptionalCapabilities = {});

    const ForwardWelcome *welcome() const;
    bool allowsPointStream(const PointStreamIdentity &identity) const;
    bool allowsSnapshotCursor(const PointSnapshotCursor &cursor) const;
    bool allowsPointBatch(const PointUpdateBatch &batch,
                          qsizetype encodedPayloadBytes) const;
    bool allowsEventBatch(const EventBatch &batch,
                          qsizetype encodedPayloadBytes) const;
    void clear();

private:
    bool matchesContext(const PointStreamIdentity &identity) const;

    ForwardWelcome m_welcome;
    QString m_reportedActualRevision;
    QSet<QString> m_capabilities;
    bool m_open = false;
};

}  // namespace powercommscada::integration::forward_
