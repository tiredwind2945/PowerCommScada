#pragma once

#include "powercommscada/integration/forward/ForwardSessionGuard.h"

#include <QCryptographicHash>
#include <QSet>

namespace powercommscada::integration::forward_ {

enum class PointSnapshotScope { Complete, AllowSubset, RecoveryDisplay };

struct PointSnapshotBoundary
{
    int schemaVersion = 1;
    PointStreamIdentity identity;
    QString snapshotId;
    int pointCount = 0;
    int chunkCount = 0;
    quint64 nextSequence = 0;
    QByteArray catalogDigest;
};

struct PointSnapshotValue
{
    QString pointId;
    QString bindingId;
    QString channelId;
    quint64 sourceGeneration = 0;
    TypedValue value;
    Quality quality;
    std::optional<SourceInstant> sourceTime;
    UtcInstant receivedTime;
    bool observed = true;
};

struct PointSnapshotChunk
{
    int schemaVersion = 1;
    PointStreamIdentity identity;
    QString snapshotId;
    int chunkIndex = 0;
    QVector<PointSnapshotValue> points;
};

struct PointSnapshotEnd : PointSnapshotBoundary
{
    QByteArray chunksSha256;
};

class PointSnapshotTransferCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;
    static constexpr int MaximumPoints = 200000;
    // A small negotiated frame can hold as little as one point.
    static constexpr int MaximumChunks = MaximumPoints;
    static constexpr int MaximumPointsPerChunk = 256;

    static bool decodeBegin(QByteArrayView payload, PointSnapshotBoundary *begin,
                            QString *error = nullptr, PointSnapshotScope scope = PointSnapshotScope::Complete);
    static bool decodeChunk(QByteArrayView payload, PointSnapshotChunk *chunk,
                            QString *error = nullptr);
    static bool decodeEnd(QByteArrayView payload, PointSnapshotEnd *end,
                          QString *error = nullptr);
};

/// 只验证流内容。调用方须把逐块输出写入与实时库隔离的暂存区；finish 成功后
/// 再原子安装并建立增量闸门。ForwardWelcome 必须来自当前已认证的会话。
class PointSnapshotVerifier final
{
public:
    bool begin(QByteArrayView payload, const ForwardWelcome &trustedWelcome,
               const QSet<QString> &trustedPointIds, QString *error = nullptr,
               PointSnapshotScope scope = PointSnapshotScope::Complete);
    bool acceptChunk(QByteArrayView payload, PointSnapshotChunk *stagingChunk,
                     QString *error = nullptr);
    bool finish(QByteArrayView payload, const PointSnapshotCursor &cursor,
                QString *error = nullptr);
    void clear();
    bool isComplete() const { return m_state == State::Complete; }
    const QHash<QString, quint64> &verifiedGenerations() const;

private:
    enum class State { Idle, Receiving, Complete, Failed };
    bool reject(QStringView reason, QString *error);

    State m_state = State::Idle;
    PointSnapshotBoundary m_begin;
    QSet<QString> m_expectedPointIds;
    QSet<QString> m_seenPointIds;
    QHash<QString, quint64> m_bindingGenerations;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    int m_nextChunkIndex = 0;
    int m_maxPayloadBytes = 0;
    bool m_allowSubset = false;
};

}  // namespace powercommscada::integration::forward_
