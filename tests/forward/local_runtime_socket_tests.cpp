#include <powercomm/forwardwire/LocalRuntimeConnection.h>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace PowerComm::ForwardWire;

class LocalRuntimeSocketTests final : public QObject {
    Q_OBJECT
private slots:
    void privateSocketExchangeAndExclusiveOwner() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        LocalRuntimeListener server; QString error; const auto path = dir.filePath("runtime.sock");
        if (!server.listen(path,&error)) QSKIP(qPrintable(QString("local socket unavailable: ")+error));
        LocalRuntimeListener duplicate; QVERIFY(!duplicate.listen(path,&error));
        LocalRuntimeConnection *accepted = nullptr;
        QObject::connect(&server,&LocalRuntimeListener::connected,&server,[&](auto *c){accepted=c;});
        auto *raw = new QLocalSocket; raw->connectToServer(path);
        QTRY_COMPARE_WITH_TIMEOUT(raw->state(),QLocalSocket::ConnectedState,3000);
        QTRY_VERIFY_WITH_TIMEOUT(accepted,3000);
        LocalRuntimeConnection client(raw); QSignalSpy serverMessages(accepted,&LocalRuntimeConnection::message);
        QSignalSpy clientMessages(&client,&LocalRuntimeConnection::message);
        const QJsonObject ping{{"schemaVersion",1},{"type","ping"},{"requestId","r1"},{"instanceId","platform"}};
        auto pong = ping; pong["type"] = "pong"; pong["instanceId"] = "runtime";
        QVERIFY(client.send(ping)); QVERIFY(client.send(ping));
        QTRY_COMPARE_WITH_TIMEOUT(serverMessages.size(),2,3000);
        QCOMPARE(serverMessages[0][0].toJsonObject(),ping);
        QVERIFY(accepted->send(pong)); QTRY_COMPARE_WITH_TIMEOUT(clientMessages.size(),1,3000);
        QCOMPARE(clientMessages[0][0].toJsonObject(),pong);
        client.close(); QTRY_VERIFY_WITH_TIMEOUT(!accepted || serverMessages.isEmpty() || raw->state() != QLocalSocket::ConnectedState,3000);
        server.close(); QVERIFY(duplicate.listen(path,&error)); duplicate.close();
        QVERIFY(QDir(dir.path()).entryList(QDir::Files|QDir::System|QDir::NoDotAndDotDot).isEmpty());
    }
    void rejectsSharedDirectory() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner|QFile::ReadGroup|QFile::ExeGroup));
        LocalRuntimeListener server; QString error;
        QVERIFY(!server.listen(dir.filePath("runtime.sock"),&error));
        QVERIFY(!error.isEmpty());
    }
    void preservesExistingOrdinaryFile() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QVERIFY(QFile::setPermissions(dir.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
        const auto path = dir.filePath("runtime.sock"); QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write("keep"),4); file.close();
        LocalRuntimeListener server; QString error; QVERIFY(!server.listen(path,&error));
        QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(),QByteArray("keep"));
    }
};
QTEST_GUILESS_MAIN(LocalRuntimeSocketTests)
#include "local_runtime_socket_tests.moc"
