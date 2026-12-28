#include "RecoveryObservationStoragePrivate.h"

#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QScopeGuard>
#include <QtEndian>
#include <cstring>
#include <utility>
#include <zlib.h>

namespace powercommscada::persistence::mysql::observation_storage {
namespace {
constexpr auto limit = PowerComm::ForwardWire::Recovery::MaximumRecordBytes;
static_assert(limit == 65536);
constexpr char magic[] = "\x89RO\x01";
constexpr char streamMagic[] = "\x89RO\x02";
constexpr qsizetype headerBytes = 8;

// Storage version 1. Frozen byte-for-byte, independent of JSON serializer
// versions. Nothing from a specific stream, account or deployment is used.
constexpr char dictionary[] =
    R"({"kind":"doublePoint","value":"off"}{"kind":"int64","value":"0"}{"kind":"float64","value":0})"
    R"({"kind":"singlePoint","value":true}{"kind":"singlePoint","value":false})"
    R"({"freshness":"stale","raw":null,"substituted":false,"test":false,"validity":"bad"})"
    R"({"context":{"captureId":"","configRevision":"","monotonicEpoch":"","nodeId":"","projectId":""},)"
    R"("kind":"observation","monotonicNanos":"","point":{"bindingId":"","channelId":"","pointId":"",)"
    R"("quality":{"freshness":"fresh","raw":{"bits":"0","protocol":"iec104"},"substituted":false,"test":false,"validity":"good"},)"
    R"("receivedTime":{"nanos":000000000,"seconds":"17"},"sequence":"","sourceGeneration":"1","sourceTime":null,)"
    R"("value":{"kind":"singlePoint","value":false}},"reason":"","schemaVersion":1,"sequence":"","storeSequence":"","streamId":""})";
constexpr uInt dictionarySize = sizeof(dictionary) - 1;
const auto *dictionaryBytes() { return reinterpret_cast<const Bytef *>(dictionary); }
}

QByteArray streamDictionary(QStringView streamId, const QByteArray &contextBytes)
{
    if (streamId.isEmpty() || streamId.size() > 64 || contextBytes.isEmpty()
        || contextBytes.size() > 1024) return {};
    // Version 2 appends these exact fragments. Both inputs are immutable
    // under the stream FK, including after raw-prefix retention.
    return QByteArray::fromRawData(dictionary, dictionarySize)
        + R"({"context":)" + contextBytes + R"(,"kind":"observation","monotonicNanos":")"
        + R"(","streamId":")" + streamId.toString().toUtf8() + R"("})";
}

struct GroupEncoder::Workspace {
    z_stream stream{};
    bool ready = deflateInit2(&stream, 1, Z_DEFLATED, 12, 5, Z_DEFAULT_STRATEGY) == Z_OK;
    ~Workspace() { if (ready) deflateEnd(&stream); }
};

GroupEncoder::GroupEncoder(QByteArray preset) : m_preset(std::move(preset)) {}
GroupEncoder::~GroupEncoder() = default;

QByteArray GroupEncoder::encode(const QByteArray &canonical)
{
    if (canonical.isEmpty() || canonical.size() > limit || canonical.front() != '{') return {};
    if (canonical.size() < 256) return canonical;

    // Reset even after falling back to plain bytes for incompressible input.
    // deflateReset discards history, unlike deflateResetKeep. Reinstall the
    // immutable dictionary so the frame matches a freshly initialized encoder.
    if (!m_workspace) {
        m_workspace = std::make_unique<Workspace>();
        if (!m_workspace->ready) return canonical;
    } else if (!m_workspace->ready || deflateReset(&m_workspace->stream) != Z_OK) {
        return canonical;
    }
    auto &stream = m_workspace->stream;
    // A reused stream must not refer to the previous input or result.
    const auto detach = qScopeGuard([&] {
        stream.next_in = nullptr;
        stream.next_out = nullptr;
        stream.avail_in = stream.avail_out = 0;
    });
    const bool v2 = !m_preset.isEmpty();
    if (deflateSetDictionary(&stream, v2 ? reinterpret_cast<const Bytef *>(m_preset.constData()) : dictionaryBytes(),
                             v2 ? uInt(m_preset.size()) : dictionarySize) != Z_OK)
        return canonical;
    QByteArray result(canonical.size() - 1, Qt::Uninitialized);
    std::memcpy(result.data(), v2 ? streamMagic : magic, 4);
    qToBigEndian<quint32>(quint32(canonical.size()), result.data() + 4);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(canonical.constData()));
    stream.avail_in = uInt(canonical.size());
    stream.next_out = reinterpret_cast<Bytef *>(result.data() + headerBytes);
    stream.avail_out = uInt(result.size() - headerBytes);
    if (deflate(&stream, Z_FINISH) != Z_STREAM_END || stream.avail_in != 0)
        return canonical;
    result.chop(stream.avail_out);
    return result;
}

QByteArray encode(const QByteArray &canonical, const QByteArray &preset)
{
    return GroupEncoder(preset).encode(canonical);
}

QByteArray decode(const QByteArray &stored, const QByteArray &preset)
{
    if (stored.isEmpty() || stored.size() > limit) return {};
    if (stored.front() == '{') return stored;
    const bool v2 = stored.startsWith(streamMagic);
    if (stored.size() <= headerBytes || (v2 ? preset.isEmpty() : !stored.startsWith(magic))) return {};
    const auto size = qFromBigEndian<quint32>(stored.constData() + 4);
    if (size > limit || size <= stored.size()) return {};

    z_stream stream{};
    if (inflateInit2(&stream, 12) != Z_OK) return {};
    const auto release = qScopeGuard([&] { inflateEnd(&stream); });
    // One spare byte lets inflate consume the trailer and detects a lie
    // about the decoded size without growing the allocation.
    QByteArray result(qsizetype(size) + 1, Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(stored.constData()) + headerBytes);
    stream.avail_in = uInt(stored.size() - headerBytes);
    stream.next_out = reinterpret_cast<Bytef *>(result.data());
    stream.avail_out = uInt(result.size());
    if (inflate(&stream, Z_FINISH) != Z_NEED_DICT
        || inflateSetDictionary(&stream, v2 ? reinterpret_cast<const Bytef *>(preset.constData()) : dictionaryBytes(),
                                v2 ? uInt(preset.size()) : dictionarySize) != Z_OK
        || inflate(&stream, Z_FINISH) != Z_STREAM_END || stream.avail_in != 0
        || stream.total_out != size || result.front() != '{') return {};
    result.chop(1);
    return result;
}

QString canonicalSizeSql(QStringView column)
{
    // The only supported column name is literal, never user supplied.
    Q_ASSERT(column == u"record_bytes");
    Q_UNUSED(column);
    return QStringLiteral(
        "(CASE WHEN LEFT(record_bytes,1)=0x7B THEN OCTET_LENGTH(record_bytes) "
        "WHEN LEFT(record_bytes,4) IN (0x89524F01,0x89524F02) AND OCTET_LENGTH(record_bytes)>8 THEN "
        "CAST(CONV(HEX(SUBSTRING(record_bytes,5,4)),16,10) AS UNSIGNED) ELSE 65536 END)");
}

} // namespace powercommscada::persistence::mysql::observation_storage
