#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QJsonObject>

namespace PowerComm::ForwardWire {

// Framing and basic envelope validation only. Callers must authenticate the
// peer and validate fields and ordering for each concrete message type.
class LocalRuntimeFrame final {
public:
    static constexpr qsizetype MaximumPayloadBytes = 1024 * 1024;
    static QByteArray encode(const QJsonObject &message);
    static bool decode(QByteArrayView payload, QJsonObject *message);
};

class LocalRuntimeFrameReader final {
public:
    enum class Status { NeedMore, Ready, Invalid };
    // At most one maximum frame may be buffered. Reports the prefix consumed;
    // take Ready before passing any remaining coalesced bytes back to feed.
    // A protocol error is terminal for this reader.
    Status feed(QByteArrayView bytes, qsizetype *consumed);
    Status status() const { return m_status; }
    QJsonObject take();
private:
    QByteArray m_buffer;
    QJsonObject m_message;
    Status m_status = Status::NeedMore;
};
}
