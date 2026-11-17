#include "powercomm/forwardwire/LocalRuntimeFrame.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QtEndian>

namespace PowerComm::ForwardWire {
namespace {
bool envelope(const QJsonObject &message) {
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$");
    if (message.value("schemaVersion") != 1) return false;
    for (const auto *name : {"type", "requestId", "instanceId"}) {
        const auto value = message.value(name);
        if (!value.isString() || !id.match(value.toString()).hasMatch()) return false;
    }
    return true;
}
}

QByteArray LocalRuntimeFrame::encode(const QJsonObject &message) {
    if (!envelope(message)) return {};
    const auto json = QJsonDocument(message).toJson(QJsonDocument::Compact);
    if (json.isEmpty() || json.size() > MaximumPayloadBytes) return {};
    QByteArray result(4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(json.size()), result.data()); result += json; return result;
}
bool LocalRuntimeFrame::decode(QByteArrayView payload, QJsonObject *message) {
    if (!message || payload.isEmpty() || payload.size() > MaximumPayloadBytes) return false;
    const QByteArray bytes(payload.data(),payload.size()); QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(bytes,&error);
    if (error.error != QJsonParseError::NoError || !doc.isObject() || !envelope(doc.object())
        || doc.toJson(QJsonDocument::Compact) != bytes) return false;
    *message = doc.object(); return true;
}

LocalRuntimeFrameReader::Status LocalRuntimeFrameReader::feed(QByteArrayView bytes, qsizetype *consumed) {
    if (!consumed) return m_status = Status::Invalid;
    *consumed = 0;
    if (m_status != Status::NeedMore) return m_status;
    if (m_buffer.size() < 4) {
        const auto count = qMin(bytes.size(), 4 - m_buffer.size());
        m_buffer.append(bytes.data(),count); *consumed += count; bytes = bytes.sliced(count);
    }
    if (m_buffer.size() < 4) return m_status;
    const auto size = qFromBigEndian<quint32>(m_buffer.constData());
    if (!size || size > LocalRuntimeFrame::MaximumPayloadBytes) return m_status = Status::Invalid;
    const auto count = qMin(bytes.size(), qsizetype(size) + 4 - m_buffer.size());
    m_buffer.append(bytes.data(),count); *consumed += count;
    if (m_buffer.size() < qsizetype(size) + 4) return m_status;
    if (!LocalRuntimeFrame::decode(QByteArrayView(m_buffer).sliced(4), &m_message))
        return m_status = Status::Invalid;
    return m_status = Status::Ready;
}
QJsonObject LocalRuntimeFrameReader::take() {
    if (m_status != Status::Ready) return {};
    auto result = m_message; m_message = {}; m_buffer.clear(); m_status = Status::NeedMore; return result;
}
}
