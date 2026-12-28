#pragma once

#include "powercommscada/integration/forward/PointSnapshotTransfer.h"

#include <QHash>

namespace powercommscada::integration::forward_ {

/// 来自 SCADA 已发布配置的流内点位归属，不从 Forward 消息推导。
struct TrustedSnapshotBinding
{
    QString bindingId;
    QString channelId;
    QString sourceProtocol;
    QString valueKind;
    quint8 typeId = 0;
};

/// 已完成校验的隔离映像。它不代表当前有效实时值；调用方仍须原子安装后
/// 才能使用 cursor 建立增量序号闸门。
struct PointSnapshotImage
{
    PointStreamIdentity identity;
    QString snapshotId;
    quint64 sessionEpoch = 0;
    quint64 nextSequence = 0;
    QHash<QString, PointSnapshotValue> points;
    QHash<QString, quint64> sourceGenerations;
    QByteArray catalogDigest;
};

/// 单个已认证会话、单个点值流分区的一次性内存暂存器。
/// 每条输入均需当前会话的 Welcome；断线、撤销接管或配置切换须 clear()。
/// 点位和来源绑定按工程容量限制；失败即丢弃全部暂存数据。
class PointSnapshotStaging final
{
public:
    bool begin(QByteArrayView payload, const ForwardWelcome &currentWelcome,
               const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
               QString *error = nullptr, PointSnapshotScope scope = PointSnapshotScope::Complete);
    bool acceptChunk(QByteArrayView payload, const ForwardWelcome &currentWelcome,
                     QString *error = nullptr);
    bool finish(QByteArrayView payload, const PointSnapshotCursor &cursor,
                const ForwardWelcome &currentWelcome, QString *error = nullptr);
    bool takeCompleted(const ForwardWelcome &currentWelcome,
                       PointSnapshotImage *image);
    void clear();
    bool isComplete() const { return m_complete; }

private:
    bool sameSession(const ForwardWelcome &welcome) const;
    bool reject(QStringView reason, QString *error);

    PointSnapshotVerifier m_verifier;
    QHash<QString, TrustedSnapshotBinding> m_trustedBindings;
    PointSnapshotImage m_image;
    quint64 m_sessionEpoch = 0;
    int m_maxBatchBytes = 0;
    bool m_receiving = false;
    bool m_complete = false;
};

}  // namespace powercommscada::integration::forward_
