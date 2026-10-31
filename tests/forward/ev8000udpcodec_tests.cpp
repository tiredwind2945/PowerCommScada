#include "ev8000udpcodec.h"

#include <QtTest>
#include <limits>

using namespace PowerCommForwarder;

class Ev8000UdpCodecTests : public QObject
{
    Q_OBJECT
private slots:
    void goldenPointValues();
    void invalidInput();
};

void Ev8000UdpCodecTests::goldenPointValues()
{
    Ev8000PointValue point{0x1234, 0x5678, Ev8000PointKind::Status, true, 0,
        QDateTime(QDate(2026, 10, 8), QTime(17, 23, 32, 569), QTimeZone::utc())};
    QByteArray output;
    QString error;
    QVERIFY2(encodeEv8000PointValue(point, &output, &error), qPrintable(error));
    QCOMPARE(output, QByteArray::fromHex("eb90eb9055341278560104b8e6d6aa02bacf397f1711080a1ace"));
    point.closed = false;
    QVERIFY(encodeEv8000PointValue(point, &output, &error));
    QCOMPARE(output, QByteArray::fromHex("eb90eb9055341278560104b8e6d6aa02b7d6397f1711080a1ad2"));
    point.kind = Ev8000PointKind::Analog;
    point.analog = -12.345678;
    QVERIFY(encodeEv8000PointValue(point, &output, &error));
    QCOMPARE(output, QByteArray::fromHex("eb90eb9055341278560008d4dacfdfbce0b2e20a2d31322e333435363738397f1711080a1abd"));
    point.analog = 1.25;
    QVERIFY(encodeEv8000PointValue(point, &output, &error));
    QVERIFY(output.contains("1.250000"));
}

void Ev8000UdpCodecTests::invalidInput()
{
    QByteArray output("old");
    QString error;
    Ev8000PointValue point;
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    QVERIFY(output.isEmpty());
    QVERIFY(!error.isEmpty());
    point.timestamp = QDateTime(QDate(1999, 12, 31), QTime(23, 59), QTimeZone::utc());
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.timestamp = QDateTime(QDate(2100, 1, 1), QTime(0, 0), QTimeZone::utc());
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.timestamp = QDateTime(QDate(2026, 1, 1), QTime(0, 0));
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.timestamp = QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::utc());
    QVERIFY(!encodeEv8000PointValue(point, nullptr, &error));
    point.kind = Ev8000PointKind::Analog;
    point.analog = std::numeric_limits<double>::infinity();
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.analog = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.analog = 1e30;
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.kind = static_cast<Ev8000PointKind>(99);
    QVERIFY(!encodeEv8000PointValue(point, &output, &error));
    point.kind = Ev8000PointKind::Status;
    QVERIFY(encodeEv8000PointValue(point, &output, &error));
    QVERIFY(error.isEmpty());
    point.timestamp = QDateTime(QDate(2099, 12, 31), QTime(23, 59, 59, 999), QTimeZone::utc());
    QVERIFY(encodeEv8000PointValue(point, &output, &error));
}

QTEST_MAIN(Ev8000UdpCodecTests)
#include "ev8000udpcodec_tests.moc"
