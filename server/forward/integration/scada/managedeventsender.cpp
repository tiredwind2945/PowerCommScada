#include "managedeventsender.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <limits>
#include <QDebug>

namespace PowerCommForwarder::Scada {
ManagedEventSender::ManagedEventSender(DurableEventQueue *queue, ForwardWelcome welcome,
    QString project, std::function<bool(QByteArrayView)> send, QObject *parent, int timeoutMs)
    : QObject(parent), m_queue(queue), m_welcome(std::move(welcome)),
      m_project(std::move(project)), m_send(std::move(send)) {
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(qMax(1, timeoutMs));
    connect(&m_deadline, &QTimer::timeout, this, &ManagedEventSender::failed);
    connect(queue, &DurableEventQueue::pageReady, this, &ManagedEventSender::page);
    connect(queue, &DurableEventQueue::eventStored, this, [this] { pump(); });
    connect(queue, &DurableEventQueue::acknowledged, this, [this](const QString &stream, quint64 next) {
        if (!m_deleting || stream != m_stream || next != m_next) return;
        m_deadline.stop(); m_busy = m_deleting = false;
        QTimer::singleShot(0, this, &ManagedEventSender::pump);
    });
    QTimer::singleShot(0, this, &ManagedEventSender::pump);
}
void ManagedEventSender::pump() {
    if (m_suspended || m_busy || !m_queue) return;
    m_busy = true;
    m_request = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_deadline.start();
    m_queue->requestPage(m_request, 0, 50);
}
void ManagedEventSender::page(const QString &id, const QJsonObject &page) {
    if (m_suspended || id != m_request || !m_busy) return;
    m_request.clear();
    if (page.contains("errorCode")) { emit failed(); return; }
    const auto items = page.value("items").toArray();
    if (items.isEmpty()) { m_busy = false; m_deadline.stop(); return; }
    QJsonObject batch{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","EventBatch"},
        {"projectId",m_project},{"nodeId",m_welcome.nodeId},{"instanceId",m_welcome.instanceId},
        {"configRevision",m_welcome.expectedConfigRevisions.value(m_project)}};
    QJsonArray events;
    QByteArray encoded;
    quint64 previous = 0;
    for (const auto &value : items) {
        const auto item = value.toObject();
        if (item.value("projectId") != m_project || item.value("nodeId") != m_welcome.nodeId) {
            emit failed(); return;
        }
        const QString stream = item.value("streamId").toString();
        if (!events.isEmpty() && stream != m_stream) break;
        m_stream = stream;
        batch.insert("streamId", stream);
        auto event = item.value("event").toObject();
        const auto localProtocol = event.take("_sourceProtocol").toString();
        if ((localProtocol == "iec61850" || event.value("quality").toObject().value("raw").toObject().value("protocol") == "iec61850")
            && !m_welcome.negotiatedCapabilities.contains("iec61850DataV1")) {
            if (!m_unsupportedNotified) {
                qWarning() << "IEC61850 SOE queue retained: peer did not negotiate iec61850DataV1";
                m_unsupportedNotified = true;
            }
            break;
        }
        bool valid = false;
        const quint64 seq = event.value("sequence").toString().toULongLong(&valid);
        if (!valid || !seq || seq == std::numeric_limits<quint64>::max()
            || (!events.isEmpty() && seq != previous + 1)) { emit failed(); return; }
        events.append(event); batch.insert("events", events);
        const auto candidate = QJsonDocument(batch).toJson(QJsonDocument::Compact);
        if (candidate.size() > m_welcome.maxBatchBytes) break;
        encoded = candidate; previous = seq; m_next = seq + 1;
    }
    if (encoded.isEmpty() && m_unsupportedNotified) { m_busy = false; m_deadline.stop(); return; }
    if (encoded.isEmpty() || !m_send(encoded)) { emit failed(); return; }
    m_deadline.start();
}
bool ManagedEventSender::acknowledge(const QJsonObject &ack) {
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (m_suspended || !m_busy || !m_request.isEmpty() || m_deleting || ack.size() != 14
        || ack.value("protocolVersion") != "1" || ack.value("schemaVersion") != 1
        || ack.value("messageType") != "DataAck" || ack.value("streamKind") != "event"
        || ack.value("projectId") != m_project || ack.value("nodeId") != m_welcome.nodeId
        || ack.value("instanceId") != m_welcome.instanceId || ack.value("streamId") != m_stream
        || ack.value("configRevision") != m_welcome.expectedConfigRevisions.value(m_project)
        || ack.value("sessionEpoch") != QString::number(m_welcome.sessionEpoch)
        || ack.value("nextSequence") != QString::number(m_next)
        || !ack.value("committedConsumers").isArray()
        || !ack.value("committedConsumers").toArray().isEmpty()) return false;
    if (ack.value("level") == "received") return ack.value("checkpointId").isNull();
    if (ack.value("level") != "locallyPersisted"
        || !idPattern.match(ack.value("checkpointId").toString()).hasMatch()) return false;
    m_deleting = true;
    m_queue->acknowledge(m_stream, m_next, "locallyPersisted", ack.value("checkpointId").toString());
    return true;
}
void ManagedEventSender::suspend() {
    // Candidate events remain durable until SCADA commits the new revision and
    // admits a fresh session; a late old-session ACK cannot advance this queue.
    m_suspended = true;
    m_deadline.stop();
    m_request.clear();
}
}
