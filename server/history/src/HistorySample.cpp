#include "powercommscada/history/HistorySample.h"

#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <utility>

namespace powercommscada::history {
namespace {
bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

QString sampleName(quint64 sequence)
{
    return QStringLiteral("sample-%1").arg(sequence);
}
}  // namespace

bool HistorySampleCodec::encode(const HistorySample &sample, QByteArray *bytes,
                                QString *error)
{
    if (!bytes || sample.sessionEpoch == 0) return fail(u"历史样本身份无效", error);
    realtime::PointPartitionSnapshot image;
    image.identity = sample.identity;
    image.snapshotId = sampleName(sample.sequence);
    image.sessionEpoch = sample.sessionEpoch;
    image.nextSequence = sample.sequence;
    image.availability = realtime::PartitionAvailability::Current;
    image.sourceGenerations.insert(sample.point.bindingId,
                                   sample.point.sourceGeneration);
    image.points.insert(sample.point.pointId, sample.point);
    QByteArray encoded;
    if (!realtime::PointPartitionCheckpointCodec::encode(image, &encoded, error)
        || encoded.size() > MaximumBytes)
        return fail(u"历史样本编码失败或超限", error);
    *bytes = std::move(encoded);
    if (error) error->clear();
    return true;
}

bool HistorySampleCodec::decode(QByteArrayView bytes, HistorySample *sample,
                                QString *error)
{
    if (!sample || bytes.isEmpty() || bytes.size() > MaximumBytes)
        return fail(u"历史样本载荷大小或输出无效", error);
    realtime::PointPartitionSnapshot image;
    if (!realtime::PointPartitionCheckpointCodec::decode(bytes, &image, error))
        return false;
    if (image.points.size() != 1 || image.sourceGenerations.size() != 1
        || image.snapshotId != sampleName(image.nextSequence)
        || image.sessionEpoch == 0 || image.sequenceExhausted)
        return fail(u"历史样本内容不是单条增量", error);
    HistorySample result;
    result.identity = std::move(image.identity);
    result.sessionEpoch = image.sessionEpoch;
    result.sequence = image.nextSequence;
    result.point = image.points.cbegin().value();
    *sample = std::move(result);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::history
