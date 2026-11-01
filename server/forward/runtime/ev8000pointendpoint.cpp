#include "ev8000pointendpoint.h"

#include <cmath>
#include <QMutexLocker>
#include <utility>

namespace PowerCommForwarder {
using namespace PowerComm::App;
namespace {
AppStatus fail(AppErrorCode code, const QString &message)
{
    return AppStatus::failure({code, message, {}, {}});
}

bool representableQuality(const Quality &q)
{
    return q.validity == Validity::Good && !q.overflow && !q.outOfRange
        && !q.badReference && !q.oscillatory && !q.failure && !q.oldData
        && !q.inconsistent && !q.inaccurate && !q.blocked && !q.substituted && !q.test;
}
}

Ev8000PointEndpoint::Ev8000PointEndpoint(Ev8000PointEndpointConfig config)
    : m_config(std::move(config)) {}

ChannelId Ev8000PointEndpoint::channelId() const { return m_config.channelId; }
EndpointCapabilities Ev8000PointEndpoint::capabilities() const
{
    return {true, false, false, false, 1, false};
}

AppStatus Ev8000PointEndpoint::start()
{
    if (state() != ChannelState::Stopped || m_config.channelId.isEmpty()
        || !m_config.timestampZone.isValid() || m_config.mappings.isEmpty()
        || (m_config.missingSourceTime != Ev8000MissingSourceTimePolicy::Reject
            && m_config.missingSourceTime != Ev8000MissingSourceTimePolicy::EncodeSendTime))
        return fail(AppErrorCode::InvalidArgument, QStringLiteral("巡视点值端点配置无效"));
    QSet<QString> bindingIds;
    QSet<quint32> destinations;
    for (const auto &mapping : m_config.mappings) {
        const auto &binding = mapping.binding;
        const quint32 destination = (quint32(mapping.station) << 16) | mapping.monitor;
        if (binding.id.isEmpty() || binding.channelId != m_config.channelId
            || !binding.enabled || binding.mode != BindingMode::DataOutput
            || !std::holds_alternative<UdpPointAddress>(binding.address)
            || bindingIds.contains(binding.id.value) || destinations.contains(destination)
            || (mapping.kind != Ev8000PointKind::Status && mapping.kind != Ev8000PointKind::Analog))
            return fail(AppErrorCode::InvalidArgument, QStringLiteral("巡视点值绑定或索引无效"));
        bindingIds.insert(binding.id.value);
        destinations.insert(destination);
    }
    QString error;
    if (!m_sender.open(m_config.localAddress, m_config.localPort,
                       m_config.remoteAddress, m_config.remotePort, &error))
        return fail(AppErrorCode::ProtocolFailure, error);
    publishState(ChannelState::Running);
    return AppStatus::success();
}

AppStatus Ev8000PointEndpoint::stop()
{
    m_sender.close();
    const auto pending = std::exchange(m_pending, {});
    for (const auto id : pending)
        publishRequestFinished({id}, {AppErrorCode::Cancelled, QStringLiteral("数据报已发送，无法撤回"), {}, {}},
                               EffectCertainty::MayHaveApplied, CompletionEvidence::ProtocolSubmitted);
    publishState(ChannelState::Stopped);
    return AppStatus::success();
}

AppStatus Ev8000PointEndpoint::submit(const EndpointRequest &request)
{
    const auto rejected = [this](AppErrorCode code, const QString &message) {
        if (m_config.statistics) {QMutexLocker lock(&m_config.statistics->mutex); ++m_config.statistics->rejectedRequests;}
        return fail(code, message);
    };
    if (state() != ChannelState::Running || request.kind != RequestKind::Publish)
        return rejected(AppErrorCode::InvalidState, QStringLiteral("巡视点值端点未运行或请求类型错误"));
    if (!request.id.value || !m_pending.isEmpty())
        return rejected(AppErrorCode::QueueFull, QStringLiteral("巡视点值端点请求上限为 1"));
    const auto *payload = std::get_if<PublishRequest>(&request.payload);
    if (!payload) return rejected(AppErrorCode::InvalidArgument, QStringLiteral("缺少点值"));
    const Ev8000PointMapping *mapping = nullptr;
    for (const auto &candidate : m_config.mappings)
        if (candidate.binding.id == payload->bindingId && candidate.binding.address == payload->address) {
            mapping = &candidate;
            break;
        }
    if (!mapping) return rejected(AppErrorCode::ReferenceNotFound, QStringLiteral("点值未匹配巡视索引"));
    // The reference wire format has no quality field. Do not silently turn
    // invalid, stale, substituted or test values into ordinary measurements.
    if (!representableQuality(payload->quality))
        return rejected(AppErrorCode::Unsupported, QStringLiteral("巡视报文无法表达该点值质量"));
    Ev8000PointValue point;
    point.station = mapping->station;
    point.monitor = mapping->monitor;
    point.kind = mapping->kind;
    if (payload->sourceTimestamp) {
        const auto &time = *payload->sourceTimestamp;
        if (time.kind != TimestampKind::AbsoluteUtc || !time.isValid() || time.quality.invalid
            || time.quality.clockFailure || time.quality.clockNotSynchronized)
            return rejected(AppErrorCode::Unsupported, QStringLiteral("巡视报文需要可信的绝对源时标"));
        point.timestamp = time.absoluteUtc.toTimeZone(m_config.timestampZone);
    } else if (m_config.missingSourceTime == Ev8000MissingSourceTimePolicy::EncodeSendTime) {
        // This field denotes transmission time, not an invented source time.
        point.timestamp = QDateTime::currentDateTimeUtc().toTimeZone(m_config.timestampZone);
    } else {
        return rejected(AppErrorCode::Unsupported, QStringLiteral("点值没有源时标，且未选择发送时刻"));
    }
    if (point.kind == Ev8000PointKind::Status) {
        const auto *value = std::get_if<bool>(&payload->value);
        if (!value) return rejected(AppErrorCode::TypeMismatch, QStringLiteral("遥信值不是布尔类型"));
        point.closed = *value;
    } else if (const auto *value = std::get_if<double>(&payload->value)) {
        point.analog = *value;
    } else if (const auto *value = std::get_if<qint64>(&payload->value)) {
        constexpr qint64 maxExact = 9007199254740992LL;
        if (*value < -maxExact || *value > maxExact)
            return rejected(AppErrorCode::Unsupported, QStringLiteral("整数无法精确转换为遥测"));
        point.analog = static_cast<double>(*value);
    } else return rejected(AppErrorCode::TypeMismatch, QStringLiteral("遥测值不是数值类型"));
    if (!std::isfinite(point.analog)) return rejected(AppErrorCode::InvalidArgument, QStringLiteral("遥测值不是有限数"));
    // The EV8000 wire format rounds analog values to six decimal places.
    // This does not alter the source observation held by the runtime.
    QString error;
    if (!m_sender.sendPointValue(point, &error)) return rejected(AppErrorCode::ProtocolFailure, error);
    if (m_config.statistics) {QMutexLocker lock(&m_config.statistics->mutex); ++m_config.statistics->sentDatagrams; m_config.statistics->lastSendTime=QDateTime::currentDateTimeUtc();}
    m_pending.insert(request.id.value);
    QMetaObject::invokeMethod(this, [this, id = request.id] {
        if (m_pending.remove(id.value))
            publishRequestFinished(id, {}, EffectCertainty::MayHaveApplied, CompletionEvidence::ProtocolSubmitted);
    }, Qt::QueuedConnection);
    return AppStatus::success();
}

void Ev8000PointEndpoint::cancel(RequestId requestId)
{
    if (m_pending.remove(requestId.value))
        publishRequestFinished(requestId, {AppErrorCode::Cancelled, QStringLiteral("数据报已发送，无法撤回"), {}, {}},
                               EffectCertainty::MayHaveApplied, CompletionEvidence::ProtocolSubmitted);
}

} // namespace PowerCommForwarder
