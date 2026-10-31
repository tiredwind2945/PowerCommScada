#include "../../server/forward/runtime/ev8000udpsender.h"

#include <QUdpSocket>
#include <QtTest>

using namespace PowerCommForwarder;

class Ev8000UdpSenderTests : public QObject
{
    Q_OBJECT
private slots:
    void pointValuesSentAsDatagrams();
    void invalidInputAndClosedSenderDoNotSend();
};

void Ev8000UdpSenderTests::pointValuesSentAsDatagrams()
{
    QUdpSocket receiver;
    QVERIFY(receiver.bind(QHostAddress::LocalHost, quint16(0)));
    Ev8000UdpSender sender;
    QString error;
    QVERIFY2(sender.open(QStringLiteral("127.0.0.1"), 0, QStringLiteral("127.0.0.1"),
                         receiver.localPort(), &error), qPrintable(error));
    Ev8000PointValue point{0x1234, 0x5678, Ev8000PointKind::Status, true, 0,
        QDateTime(QDate(2026, 10, 30), QTime(14, 5, 12, 345), QTimeZone::utc())};
    for (auto kind : {Ev8000PointKind::Status, Ev8000PointKind::Analog}) {
        point.kind = kind;
        point.analog = 42.125;
        QByteArray expected;
        QVERIFY(encodeEv8000PointValue(point, &expected, &error));
        QVERIFY2(sender.sendPointValue(point, &error), qPrintable(error));
        QTRY_VERIFY(receiver.hasPendingDatagrams());
        QByteArray received(receiver.pendingDatagramSize(), Qt::Uninitialized);
        QCOMPARE(receiver.readDatagram(received.data(), received.size()), qint64(expected.size()));
        QCOMPARE(received, expected);
        QVERIFY(!receiver.hasPendingDatagrams());
    }
}

void Ev8000UdpSenderTests::invalidInputAndClosedSenderDoNotSend()
{
    QUdpSocket receiver;
    QVERIFY(receiver.bind(QHostAddress::LocalHost, quint16(0)));
    Ev8000UdpSender sender;
    QString error;
    Ev8000PointValue point{1, 2, Ev8000PointKind::Status, true, 0, {}};
    QVERIFY(!sender.sendPointValue(point, &error));
    QVERIFY(!sender.open(QStringLiteral("127.0.0.1"), 0, QStringLiteral("0.0.0.0"),
                         receiver.localPort(), &error));
    QVERIFY(sender.open(QStringLiteral("127.0.0.1"), 0, QStringLiteral("127.0.0.1"),
                        receiver.localPort(), &error));
    QVERIFY(!sender.sendPointValue(point, &error));
    QVERIFY(!receiver.waitForReadyRead(50));
    sender.close();
    point.timestamp = QDateTime(QDate(2026, 10, 30), QTime(14, 5), QTimeZone::utc());
    QVERIFY(!sender.sendPointValue(point, &error));
    QVERIFY(!receiver.waitForReadyRead(50));
}

QTEST_MAIN(Ev8000UdpSenderTests)
#include "ev8000udpsender_tests.moc"
