#pragma once

#include <QByteArrayView>
#include <QString>
#include <QVector>

#include <optional>
#include <variant>

namespace powercommscada::integration::forward_ {

enum class DoublePointState { Intermediate, Off, On, Indeterminate };
enum class Validity { Good, Suspect, Bad };
enum class Freshness { Fresh, Stale, Unknown };
enum class TimePrecision { Second, Millisecond, Microsecond, Nanosecond, Unknown };

struct DecimalValue
{
    qint64 coefficient = 0;
    int scale = 0;
};

struct EnumerationValue
{
    QString code;
};

using TypedValue = std::variant<bool, DoublePointState, qint64, quint64,
                                double, DecimalValue, EnumerationValue, QString>;

struct RawQuality
{
    QString protocol;
    quint64 bits = 0;
};

struct Quality
{
    Validity validity = Validity::Bad;
    Freshness freshness = Freshness::Unknown;
    bool test = false;
    bool substituted = false;
    std::optional<RawQuality> raw;
};

struct UtcInstant
{
    qint64 seconds = 0;
    quint32 nanos = 0;
};

struct SourceInstant
{
    UtcInstant instant;
    TimePrecision precision = TimePrecision::Unknown;
    bool trusted = false;
};

struct PointUpdate
{
    QString pointId;
    QString bindingId;
    QString channelId;
    quint64 sourceGeneration = 0;
    quint64 sequence = 0;
    TypedValue value;
    Quality quality;
    std::optional<SourceInstant> sourceTime;
    UtcInstant receivedTime;
};

struct PointUpdateBatch
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
    QVector<PointUpdate> updates;
};

/// 对未认证的线格式仍先做严格解码；节点身份、工程归属、配置版本和
/// sourceGeneration/sequence 的最新值判断由纳管会话在接收前另行校验。
class PointUpdateBatchCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;
    static constexpr qsizetype MaximumUpdates = 1024;

    static bool decode(QByteArrayView payload, PointUpdateBatch *batch,
                       QString *error = nullptr);
};

}  // namespace powercommscada::integration::forward_
