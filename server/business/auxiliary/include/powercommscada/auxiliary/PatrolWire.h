#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QTimeZone>
#include <QVector>

#include <optional>

namespace powercommscada::auxiliary {

enum class PatrolNotice { ManualStatus, ManualAnalog, StatusClosed, StatusOpen, AnalogHigh, AnalogLow };

struct PatrolReport {
    quint16 station = 0;
    quint16 monitor = 0;
    std::optional<double> value;
    QDateTime observedAt;
    std::optional<bool> success;
};

// Send the wall-clock fields in the supplied station time. An invalid timestamp returns no frame.
QByteArray encodePatrolNotice(quint16 station, quint16 monitor, PatrolNotice notice, const QDateTime &localTime);

// A result row has no source time. A measurement row contains both value and observation time.
std::optional<QVector<PatrolReport>> decodePatrolReport(const QByteArray &bytes, const QTimeZone &timeZone);

} // namespace powercommscada::auxiliary
