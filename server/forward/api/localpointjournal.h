#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QQueue>
#include <QString>

namespace PowerCommForwarder {
// Ephemeral ordered changes; readers behind the bounded retention window must
// recapture a snapshot instead of silently receiving a discontinuous stream.
class LocalPointJournal final {
public:
    static constexpr qsizetype MaximumEvents=4096;
    struct Read { bool ok=false; QJsonArray events; };
    LocalPointJournal();
    void reset();
    void append(const QString &pointId,const QJsonValue &current);
    Read read(const QString &epoch,quint64 after) const;
    QString epoch() const { return m_epoch; }
    quint64 nextSequence() const { return m_next; }
    quint64 firstSequence() const;
    quint64 dropped() const { return m_dropped; }
    qsizetype size() const { return m_events.size(); }
private:
    QQueue<QJsonObject> m_events;
    QString m_epoch;
    quint64 m_next=1,m_dropped=0;
};
}
