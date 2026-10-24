#pragma once
#include "powercommscada/integration/forward/ForwardSessionCloseReason.h"
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>

namespace powercommscada::app {
struct ForwardNodeConnectionObservation {
    enum class Status { Unknown, Connected, Disconnected };
    Status status = Status::Unknown;
    quint64 sessionEpoch = 0;
    QDateTime observedTime;
    integration::forward_::ForwardSessionCloseReason disconnectReason =
        integration::forward_::ForwardSessionCloseReason::None;
    QJsonObject json() const {
        const bool known = status != Status::Unknown && sessionEpoch && observedTime.isValid();
        QJsonObject result{{"schemaVersion",1},{"status",known ? (status==Status::Connected?"connected":"disconnected") : "unknown"},
            {"sessionEpoch",QString::number(known?sessionEpoch:0)},
            {"observedTime",known?QJsonValue(QJsonObject{{"seconds",QString::number(observedTime.toSecsSinceEpoch())},
                {"nanos",observedTime.time().msec()*1000000}}):QJsonValue(QJsonValue::Null)}};
        const auto reason = integration::forward_::forwardSessionCloseReasonName(disconnectReason);
        if (known && status == Status::Disconnected && !reason.isEmpty())
            result.insert("disconnectReason", reason);
        return result;
    }
};
// Current-process evidence only; no event archive, alarm occurrence or action.
// Capacity is fixed by trusted deployment registrations, never peer input.
class ForwardNodeConnectionMonitor {
public:
    static constexpr qsizetype MaximumNodes = 4096;
    bool reset(const QSet<QString> &nodes = {}) {
        QMutexLocker lock(&m_mutex); m_nodes.clear();
        if (nodes.size()>MaximumNodes || nodes.contains(QString{})) return false;
        for (const auto &node:nodes) m_nodes.insert(node,{});
        return true;
    }
    bool observe(const QString &node, quint64 epoch, bool connected, const QDateTime &time,
        integration::forward_::ForwardSessionCloseReason reason = integration::forward_::ForwardSessionCloseReason::None) {
        QMutexLocker lock(&m_mutex);
        auto it=m_nodes.find(node);
        if (it==m_nodes.end() || !epoch || !time.isValid()) return false;
        if (connected) {
            if (epoch<=it->sessionEpoch) return false;
        } else if (epoch!=it->sessionEpoch || it->status!=ForwardNodeConnectionObservation::Status::Connected) return false;
        *it={connected?ForwardNodeConnectionObservation::Status::Connected:ForwardNodeConnectionObservation::Status::Disconnected,
            epoch,time.toUTC(), connected ? integration::forward_::ForwardSessionCloseReason::None : reason};
        return true;
    }
    ForwardNodeConnectionObservation read(QStringView node) const {
        QMutexLocker lock(&m_mutex);return m_nodes.value(node.toString());
    }
private:
    mutable QMutex m_mutex;
    QHash<QString,ForwardNodeConnectionObservation> m_nodes;
};
}
