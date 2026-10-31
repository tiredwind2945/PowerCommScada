#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace PowerCommForwarder {

// EV8000's digital-twin point-value response uses an explicitly mapped station
// and monitoring index. The timestamp must have an explicit receiver-agreed
// time zone; a missing source timestamp must not be replaced with receive time.
enum class Ev8000PointKind { Status, Analog };

struct Ev8000PointValue {
    quint16 station = 0;
    quint16 monitor = 0;
    Ev8000PointKind kind = Ev8000PointKind::Status;
    bool closed = false;
    double analog = 0;
    QDateTime timestamp;
};

// On failure, output is cleared. EV8000's two-digit year is limited to 2000–2099.
bool encodeEv8000PointValue(const Ev8000PointValue &point,
                            QByteArray *output, QString *error);

} // namespace PowerCommForwarder
