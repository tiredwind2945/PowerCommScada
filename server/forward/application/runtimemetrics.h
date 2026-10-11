#pragma once

#include <powercomm/app/protocol/iprotocolendpoint.h>
#include <QJsonObject>
#include <QVector>
#include <QHash>

namespace PowerCommForwarder {

// Fixed-memory samples use the service's monotonic clock, independently of HTTP reads.
class RuntimeMetrics final {
public:
    static constexpr qint64 TargetWindowMs = 10000;
    void reset();
    void sample(qint64 monotonicMs, const QString &utc,
                const QVector<PowerComm::App::ChannelStatisticsSnapshot> &channels);
    QJsonObject summary(qint64 nowMs, bool hasRuntime) const;
    QJsonObject channel(const QString &id) const;
    QString epoch() const;
private:
    struct Counters {
        quint64 receivedPoints = 0, submittedPoints = 0, receivedBytes = 0, sentBytes = 0;
    };
    struct Sample {
        qint64 at = 0;
        QString utc;
        QHash<QString,Counters> channels;
        Counters totals;
        bool overflow = false;
    };
    static bool add(Counters *target, const Counters &source);
    static bool decreased(const Counters &current, const Counters &previous);
    static QJsonObject counters(const Counters &value);
    static QJsonObject rates(const Counters &current, const Counters &previous, qint64 elapsed);
    QVector<Sample> m_samples;
    QString m_epoch = QStringLiteral("0");
};

} // namespace PowerCommForwarder
