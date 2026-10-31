#include "ev8000udpcodec.h"

#include <cmath>

namespace PowerCommForwarder {
namespace {

void append16(QByteArray &bytes, quint16 value)
{
    bytes.append(static_cast<char>(value & 0xff));
    bytes.append(static_cast<char>((value >> 8) & 0xff));
}

} // namespace

bool encodeEv8000PointValue(const Ev8000PointValue &point,
                            QByteArray *output, QString *error)
{
    if (error) error->clear();
    if (!output) {
        if (error) *error = QStringLiteral("Missing output buffer");
        return false;
    }
    output->clear();
    if (!point.timestamp.isValid() || point.timestamp.timeSpec() == Qt::LocalTime
        || point.timestamp.date().year() < 2000 || point.timestamp.date().year() > 2099) {
        if (error) *error = QStringLiteral("Timestamp needs an explicit time zone and year 2000–2099");
        return false;
    }

    QByteArray value;
    QByteArray attribute;
    char type;
    switch (point.kind) {
    case Ev8000PointKind::Status:
        type = 1;
        attribute = QByteArray::fromHex("b8e6d6aa"); // 告知, GBK
        value = QByteArray::fromHex(point.closed ? "bacf" : "b7d6"); // 合 / 分
        break;
    case Ev8000PointKind::Analog:
        if (!std::isfinite(point.analog)) {
            if (error) *error = QStringLiteral("Analog value must be finite");
            return false;
        }
        type = 0;
        attribute = QByteArray::fromHex("d4dacfdfbce0b2e2"); // 在线监测, GBK
        value = QString::number(point.analog, 'f', 6).toLatin1();
        if (value.size() > 32) {
            if (error) *error = QStringLiteral("Analog value exceeds EV8000 field length");
            return false;
        }
        break;
    default:
        if (error) *error = QStringLiteral("Unsupported point kind");
        return false;
    }

    QByteArray bytes = QByteArray::fromHex("eb90eb9055");
    append16(bytes, point.station);
    append16(bytes, point.monitor);
    bytes.append(type);
    bytes.append(char(attribute.size()));
    bytes.append(attribute);
    bytes.append(char(value.size()));
    bytes.append(value);

    const QTime time = point.timestamp.time();
    const QDate date = point.timestamp.date();
    append16(bytes, quint16(time.second() * 1000 + time.msec()));
    bytes.append(char(time.minute()));
    bytes.append(char(time.hour()));
    bytes.append(char(date.day()));
    bytes.append(char(date.month()));
    bytes.append(char(date.year() - 2000));

    quint8 sum = 0;
    for (qsizetype i = 5; i < bytes.size(); ++i)
        sum = quint8(sum + static_cast<quint8>(bytes.at(i)));
    bytes.append(static_cast<char>(sum));
    *output = bytes;
    return true;
}

} // namespace PowerCommForwarder
