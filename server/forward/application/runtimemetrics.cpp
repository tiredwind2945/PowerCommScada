#include "runtimemetrics.h"
#include <limits>

namespace PowerCommForwarder {

void RuntimeMetrics::reset() {
    qsizetype digit=m_epoch.size()-1;
    while (digit>=0 && m_epoch.at(digit)=='9') {m_epoch[digit]='0';--digit;}
    if (digit<0) m_epoch.prepend('1');
    else m_epoch[digit]=QChar(m_epoch.at(digit).unicode()+1);
    m_samples.clear();
}
QString RuntimeMetrics::epoch() const { return m_epoch; }
bool RuntimeMetrics::add(Counters *target, const Counters &source) {
    const auto checked=[](quint64 *value, quint64 increment) {
        if (increment>std::numeric_limits<quint64>::max()-*value) return false;
        *value+=increment;return true;
    };
    return checked(&target->receivedPoints,source.receivedPoints)
        && checked(&target->submittedPoints,source.submittedPoints)
        && checked(&target->receivedBytes,source.receivedBytes)
        && checked(&target->sentBytes,source.sentBytes);
}
bool RuntimeMetrics::decreased(const Counters &current, const Counters &previous) {
    return current.receivedPoints<previous.receivedPoints || current.submittedPoints<previous.submittedPoints
        || current.receivedBytes<previous.receivedBytes || current.sentBytes<previous.sentBytes;
}
QJsonObject RuntimeMetrics::counters(const Counters &value) {
    return {{"receivedPoints",QString::number(value.receivedPoints)},
        {"submittedPoints",QString::number(value.submittedPoints)},
        {"receivedBytes",QString::number(value.receivedBytes)},{"sentBytes",QString::number(value.sentBytes)}};
}
QJsonObject RuntimeMetrics::rates(const Counters &current, const Counters &previous, qint64 elapsed) {
    const double seconds=double(elapsed)/1000.0;
    return {{"receivedPointsPerSecond",double(current.receivedPoints-previous.receivedPoints)/seconds},
        {"submittedPointsPerSecond",double(current.submittedPoints-previous.submittedPoints)/seconds},
        {"receivedBytesPerSecond",double(current.receivedBytes-previous.receivedBytes)/seconds},
        {"sentBytesPerSecond",double(current.sentBytes-previous.sentBytes)/seconds}};
}
void RuntimeMetrics::sample(qint64 monotonicMs, const QString &utc,
    const QVector<PowerComm::App::ChannelStatisticsSnapshot> &channels) {
    if (!m_samples.isEmpty() && monotonicMs==m_samples.last().at) return;
    Sample next;next.at=monotonicMs;next.utc=utc;
    for (const auto &channel:channels) {
        const Counters value{channel.receivedPointCount,channel.transmittedPointCount,
                             channel.receivedByteCount,channel.transmittedByteCount};
        next.channels.insert(channel.channelId.value,value);
        if (!add(&next.totals,value)) next.overflow=true;
    }
    if (!m_samples.isEmpty()) {
        const auto &previous=m_samples.last();
        bool resetNeeded=monotonicMs<previous.at || next.channels.size()!=previous.channels.size();
        for (auto it=next.channels.cbegin();it!=next.channels.cend();++it) {
            const auto before=previous.channels.constFind(it.key());
            if (before==previous.channels.cend() || decreased(it.value(),before.value())) resetNeeded=true;
        }
        if (resetNeeded) reset();
    }
    m_samples.append(std::move(next));
    // Keep the closest baseline at or before the target boundary; delayed ticks
    // report their actual duration rather than pretending to cover exactly 10 s.
    while (m_samples.size()>2 && m_samples.at(1).at<=monotonicMs-TargetWindowMs) m_samples.removeFirst();
    while (m_samples.size()>12) m_samples.removeFirst();
}
QJsonObject RuntimeMetrics::summary(qint64 nowMs, bool hasRuntime) const {
    const bool present=!m_samples.isEmpty();
    const bool active=present && !m_samples.last().channels.isEmpty();
    const bool overflow=present && m_samples.last().overflow;
    const qint64 elapsed=active && m_samples.size()>1?m_samples.last().at-m_samples.first().at:0;
    const bool measurable=hasRuntime && active && elapsed>0 && !overflow && !m_samples.first().overflow;
    const QString status=!hasRuntime?"no-runtime":!active?"idle":overflow?"overflow":measurable?"measured":"warmup";
    QJsonObject result{{"runtimeEpoch",epoch()},{"status",status},{"targetWindowMs",TargetWindowMs},
        {"elapsedWindowMs",elapsed},{"sampledAt",present?QJsonValue(m_samples.last().utc):QJsonValue(QJsonValue::Null)},
        {"sampleAgeMs",present?QJsonValue(qMax(qint64(0),nowMs-m_samples.last().at)):QJsonValue(QJsonValue::Null)},
        {"counterOverflow",overflow},{"counters",overflow?QJsonValue(QJsonValue::Null):QJsonValue(counters(present?m_samples.last().totals:Counters{}))},
        {"rates",measurable?QJsonValue(rates(m_samples.last().totals,m_samples.first().totals,elapsed)):QJsonValue(QJsonValue::Null)}};
    return result;
}
QJsonObject RuntimeMetrics::channel(const QString &id) const {
    const bool present=!m_samples.isEmpty() && m_samples.last().channels.contains(id);
    const qint64 elapsed=present && m_samples.size()>1?m_samples.last().at-m_samples.first().at:0;
    const bool measurable=elapsed>0 && m_samples.first().channels.contains(id);
    return {{"rates",measurable?QJsonValue(rates(m_samples.last().channels.value(id),m_samples.first().channels.value(id),elapsed)):QJsonValue(QJsonValue::Null)},
        {"rateStatus",!present?"idle":measurable?"measured":"warmup"},{"rateWindowMs",elapsed}};
}

} // namespace PowerCommForwarder
