#pragma once

#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/realtime/PointPartitionStore.h"
#include <QJsonObject>

namespace powercommscada::integration::forward_ {

struct AlarmRecoveryAnchor {
    QString anchorId;
    PointStreamIdentity identity;
    quint64 sessionEpoch = 0;
    QString snapshotId;
    quint64 pointNextSequence = 0;
    QByteArray chunksSha256;
    QString eventStreamId;
    quint64 eventReplayFrom = 0, eventNextSequence = 0;
    QString captureId;
    std::optional<QJsonObject> observationCursor;
    QString observationBoundaryId;
    // Present only in wire v3. Binds coverage, including unobserved inputs.
    QByteArray catalogDigest;
};

class AlarmRecoveryAnchorCodec final {
public:
    static constexpr qsizetype MaximumPayloadBytes = 16 * 1024;
    static constexpr quint64 MaximumReplayEvents = 10000;
    static bool validate(const AlarmRecoveryAnchor &);
    static bool decode(QByteArrayView payload, AlarmRecoveryAnchor *, QString *error = nullptr);
    static QJsonObject json(const AlarmRecoveryAnchor &);
    static bool matchesSnapshot(const AlarmRecoveryAnchor &, const realtime::PointPartitionSnapshot &,
                                const QByteArray &verifiedChunksSha256);
    static QByteArray acknowledgement(const AlarmRecoveryAnchor &);
};

} // namespace powercommscada::integration::forward_
