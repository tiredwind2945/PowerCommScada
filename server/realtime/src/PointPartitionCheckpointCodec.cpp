#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QStringList>

#include <type_traits>
#include <utility>

namespace powercommscada::realtime {
namespace {

constexpr char Magic[] = "PCSRv001";
constexpr char CoverageMagic[] = "PCSRv002";
constexpr qsizetype HeaderBytes = 8 + 32;

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

void configure(QDataStream *stream)
{
    stream->setVersion(QDataStream::Qt_6_0);
    stream->setByteOrder(QDataStream::BigEndian);
}

void writeValue(QDataStream &stream, const TypedValue &value)
{
    stream << quint8(value.index());
    std::visit([&stream](const auto &item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>) stream << quint8(item ? 1 : 0);
        else if constexpr (std::is_same_v<T, DoublePointState>)
            stream << quint8(item);
        else if constexpr (std::is_same_v<T, DecimalValue>)
            stream << item.coefficient << qint32(item.scale);
        else if constexpr (std::is_same_v<T, EnumerationValue>)
            stream << item.code;
        else stream << item;
    }, value);
}

bool readFlag(QDataStream &stream, bool *value)
{
    quint8 flag = 0;
    stream >> flag;
    if (stream.status() != QDataStream::Ok || flag > 1) return false;
    *value = flag == 1;
    return true;
}

bool readValue(QDataStream &stream, TypedValue *value)
{
    quint8 kind = 0;
    stream >> kind;
    switch (kind) {
    case 0: {
        bool item = false;
        if (!readFlag(stream, &item)) return false;
        *value = item;
        break;
    }
    case 1: {
        quint8 item = 0;
        stream >> item;
        if (item > 3) return false;
        *value = DoublePointState(item);
        break;
    }
    case 2: {
        qint64 item = 0;
        stream >> item;
        *value = item;
        break;
    }
    case 3: {
        quint64 item = 0;
        stream >> item;
        *value = item;
        break;
    }
    case 4: {
        double item = 0;
        stream >> item;
        *value = item;
        break;
    }
    case 5: {
        DecimalValue item;
        qint32 scale = 0;
        stream >> item.coefficient >> scale;
        item.scale = scale;
        *value = item;
        break;
    }
    case 6: {
        EnumerationValue item;
        stream >> item.code;
        *value = std::move(item);
        break;
    }
    case 7: {
        QString item;
        stream >> item;
        *value = std::move(item);
        break;
    }
    default: return false;
    }
    return stream.status() == QDataStream::Ok;
}

void writePoint(QDataStream &stream, const PointState &point)
{
    stream << point.pointId << point.bindingId << point.channelId
           << point.sourceGeneration;
    writeValue(stream, point.value);
    stream << quint8(point.quality.validity) << quint8(point.quality.freshness)
           << quint8(point.quality.test ? 1 : 0)
           << quint8(point.quality.substituted ? 1 : 0)
           << quint8(point.quality.raw ? 1 : 0);
    if (point.quality.raw)
        stream << point.quality.raw->protocol << point.quality.raw->bits;
    stream << quint8(point.sourceTime ? 1 : 0);
    if (point.sourceTime)
        stream << point.sourceTime->instant.seconds
               << point.sourceTime->instant.nanos
               << quint8(point.sourceTime->precision)
               << quint8(point.sourceTime->trusted ? 1 : 0);
    stream << point.receivedTime.seconds << point.receivedTime.nanos;
}

bool readPoint(QDataStream &stream, PointState *point)
{
    stream >> point->pointId >> point->bindingId >> point->channelId
           >> point->sourceGeneration;
    if (!readValue(stream, &point->value)) return false;
    quint8 validity = 0;
    quint8 freshness = 0;
    stream >> validity >> freshness;
    point->quality.validity = Validity(validity);
    point->quality.freshness = Freshness(freshness);
    if (!readFlag(stream, &point->quality.test)
        || !readFlag(stream, &point->quality.substituted)) return false;
    bool hasRaw = false;
    if (!readFlag(stream, &hasRaw)) return false;
    if (hasRaw) {
        RawQuality raw;
        stream >> raw.protocol >> raw.bits;
        point->quality.raw = std::move(raw);
    }
    bool hasSourceTime = false;
    if (!readFlag(stream, &hasSourceTime)) return false;
    if (hasSourceTime) {
        SourceInstant source;
        quint8 precision = 0;
        stream >> source.instant.seconds >> source.instant.nanos >> precision;
        source.precision = TimePrecision(precision);
        if (!readFlag(stream, &source.trusted)) return false;
        point->sourceTime = source;
    }
    stream >> point->receivedTime.seconds >> point->receivedTime.nanos;
    return stream.status() == QDataStream::Ok;
}

bool validSnapshot(const PointPartitionSnapshot &snapshot)
{
    PointPartitionStore validator;
    return validator.restoreStale(snapshot);
}

}  // namespace

bool PointPartitionCheckpointCodec::encode(
    const PointPartitionSnapshot &snapshot, QByteArray *bytes, QString *error)
{
    if (!bytes || !validSnapshot(snapshot))
        return fail(u"检查点快照无效", error);
    QByteArray body;
    QDataStream stream(&body, QIODevice::WriteOnly);
    configure(&stream);
    stream << snapshot.identity.projectId << snapshot.identity.nodeId
           << snapshot.identity.instanceId << snapshot.identity.configRevision
           << snapshot.identity.streamId << snapshot.snapshotId
           << snapshot.sessionEpoch << snapshot.nextSequence
           << quint8(snapshot.sequenceExhausted ? 1 : 0)
           << quint8(snapshot.availability == PartitionAvailability::Current ? 0 : 1);
    QStringList bindingIds = snapshot.sourceGenerations.keys();
    bindingIds.sort(Qt::CaseSensitive);
    stream << quint32(bindingIds.size());
    for (const QString &bindingId : bindingIds)
        stream << bindingId << snapshot.sourceGenerations.value(bindingId);
    QStringList pointIds = snapshot.points.keys();
    pointIds.sort(Qt::CaseSensitive);
    stream << quint32(pointIds.size());
    for (const QString &pointId : pointIds)
        writePoint(stream, snapshot.points.value(pointId));
    if (snapshot.coverage) {
        stream << snapshot.coverage->catalogDigest;
        auto ids = snapshot.coverage->entries.keys();
        ids.sort(Qt::CaseSensitive);
        stream << quint32(ids.size());
        for (const auto &id : ids) {
            const auto &entry = snapshot.coverage->entries.constFind(id).value();
            const auto &binding = entry.binding;
            stream << binding.pointId << binding.bindingId << binding.channelId
                   << binding.sourceProtocol << binding.valueKind << binding.typeId
                   << quint8(entry.availability) << entry.baselineSequence;
        }
    }
    if (stream.status() != QDataStream::Ok || body.size() > MaximumBytes - HeaderBytes)
        return fail(u"检查点编码失败或超限", error);
    QByteArray result(snapshot.coverage ? CoverageMagic : Magic, 8);
    result += QCryptographicHash::hash(body, QCryptographicHash::Sha256);
    result += body;
    *bytes = std::move(result);
    if (error) error->clear();
    return true;
}

bool PointPartitionCheckpointCodec::decode(
    QByteArrayView bytes, PointPartitionSnapshot *snapshot, QString *error)
{
    if (!snapshot || bytes.size() <= HeaderBytes || bytes.size() > MaximumBytes)
        return fail(u"检查点载荷大小无效", error);
    const QByteArray frame = bytes.toByteArray();
    const bool coverage = frame.left(8) == QByteArray(CoverageMagic, 8);
    if (!coverage && frame.left(8) != QByteArray(Magic, 8))
        return fail(u"检查点版本无效", error);
    QByteArray body = frame.mid(HeaderBytes);
    if (frame.mid(8, 32)
        != QCryptographicHash::hash(body, QCryptographicHash::Sha256))
        return fail(u"检查点摘要不匹配", error);
    QDataStream stream(&body, QIODevice::ReadOnly);
    configure(&stream);
    PointPartitionSnapshot result;
    quint8 exhausted = 0;
    quint8 availability = 0;
    stream >> result.identity.projectId >> result.identity.nodeId
           >> result.identity.instanceId >> result.identity.configRevision
           >> result.identity.streamId >> result.snapshotId
           >> result.sessionEpoch >> result.nextSequence
           >> exhausted >> availability;
    if (stream.status() != QDataStream::Ok || exhausted > 1 || availability > 1)
        return fail(u"检查点头部无效", error);
    result.sequenceExhausted = exhausted == 1;
    result.availability = availability == 0 ? PartitionAvailability::Current
                                            : PartitionAvailability::Stale;
    quint32 bindingCount = 0;
    stream >> bindingCount;
    if (stream.status() != QDataStream::Ok
        || bindingCount > PointPartitionStore::MaximumSourceBindings)
        return fail(u"检查点来源数量无效", error);
    for (quint32 i = 0; i < bindingCount; ++i) {
        QString id;
        quint64 generation = 0;
        stream >> id >> generation;
        if (stream.status() != QDataStream::Ok
            || result.sourceGenerations.contains(id))
            return fail(u"检查点来源重复或截断", error);
        result.sourceGenerations.insert(std::move(id), generation);
    }
    quint32 pointCount = 0;
    stream >> pointCount;
    if (stream.status() != QDataStream::Ok
        || pointCount > PointPartitionStore::MaximumPoints)
        return fail(u"检查点点位数量无效", error);
    for (quint32 i = 0; i < pointCount; ++i) {
        PointState point;
        if (!readPoint(stream, &point) || result.points.contains(point.pointId))
            return fail(u"检查点点位重复或无效", error);
        result.points.insert(point.pointId, std::move(point));
    }
    if (coverage) {
        PointCoverageSnapshot directory;
        quint32 count = 0;
        stream >> directory.catalogDigest >> count;
        if (stream.status() != QDataStream::Ok || count > PointPartitionStore::MaximumPoints)
            return fail(u"检查点覆盖目录数量无效", error);
        for (quint32 i = 0; i < count; ++i) {
            PointCoverageEntry entry;
            auto &binding = entry.binding;
            quint8 availability = 0;
            stream >> binding.pointId >> binding.bindingId >> binding.channelId
                   >> binding.sourceProtocol >> binding.valueKind >> binding.typeId
                   >> availability >> entry.baselineSequence;
            entry.availability = PointAvailability(availability);
            if (stream.status() != QDataStream::Ok || directory.entries.contains(binding.pointId))
                return fail(u"检查点覆盖目录重复或截断", error);
            const auto id = binding.pointId;
            directory.entries.insert(id, std::move(entry));
        }
        result.coverage = std::move(directory);
    }
    if (stream.status() != QDataStream::Ok || !stream.atEnd()
        || !validSnapshot(result))
        return fail(u"检查点内容无效", error);
    result.availability = PartitionAvailability::Stale;
    *snapshot = std::move(result);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::realtime
