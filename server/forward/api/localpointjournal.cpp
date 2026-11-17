#include "localpointjournal.h"
#include <QJsonObject>
#include <QUuid>
#include <limits>

namespace PowerCommForwarder {
LocalPointJournal::LocalPointJournal() { reset(); }
void LocalPointJournal::reset() {
    m_events.clear(); m_next=1; m_epoch=QUuid::createUuid().toString(QUuid::WithoutBraces);
}
void LocalPointJournal::append(const QString &id,const QJsonValue &current) {
    if (m_next==std::numeric_limits<quint64>::max()) reset();
    if (m_events.size()>=MaximumEvents) {
        m_events.dequeue(); if (m_dropped<std::numeric_limits<quint64>::max()) ++m_dropped;
    }
    m_events.enqueue(QJsonObject{{"sequence",QString::number(m_next++)},{"id",id},{"current",current}});
}
LocalPointJournal::Read LocalPointJournal::read(const QString &epoch,quint64 after) const {
    const auto first=firstSequence();
    if (epoch!=m_epoch || after>=m_next || after<first-1) return {};
    Read result; result.ok=true;
    for (const auto &event : m_events) {
        if (event.value("sequence").toString().toULongLong()>after) result.events.append(event);
        if (result.events.size()>=256) break;
    }
    return result;
}
quint64 LocalPointJournal::firstSequence() const {
    return m_events.isEmpty()?m_next:m_events.first().value("sequence").toString().toULongLong();
}
}
