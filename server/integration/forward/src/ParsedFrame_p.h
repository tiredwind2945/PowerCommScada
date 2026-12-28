#pragma once

#include "powercommscada/integration/forward/PointBatchApplier.h"
#include <QJsonDocument>
#include <QJsonObject>

namespace powercommscada::integration::forward_::wire {

// A synchronous, non-owning view for one size-bounded dispatch. Never pass a
// separately supplied object and length to the decoder. Snapshot staging and
// sequence checks must still see the original bytes and negotiated limits.
class ParsedFrame final
{
public:
    explicit ParsedFrame(QByteArrayView input)
        : payload(input), document(QJsonDocument::fromJson(
              QByteArray::fromRawData(input.data(), input.size()))) {}
    ParsedFrame(const ParsedFrame &) = delete;
    const QByteArrayView payload;
    const QJsonDocument document;

    bool decodeUpdates(PointUpdateBatch *batch, QString *error) const;
    bool decodeEvidence(realtime::PointEvidenceBatch *output, QString *error) const;
    PointBatchApplyOutcome applyUpdates(
        const ForwardSessionGuard &session,
        const QHash<QString, TrustedSnapshotBinding> &trustedBindings,
        realtime::PointPartitionStore *partition, PointBatchSequenceGate *sequenceGate,
        QString *error, realtime::PointPartitionBatch *applied) const;
};

} // namespace powercommscada::integration::forward_::wire
