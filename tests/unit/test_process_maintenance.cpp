#include "../../server/shared/maintenance/ProcessMaintenance.h"
#include <QTemporaryDir>
#include <QtTest>
using powercomm::maintenance::ProcessMaintenance;
class ProcessMaintenanceTests: public QObject {
    Q_OBJECT
    static QJsonObject read(const QString &path) {QFile f(path);if(!f.open(QIODevice::ReadOnly))return {};return QJsonDocument::fromJson(f.readAll()).object();}
    static void write(const QString &path,const QJsonObject &value) {QFile f(path);QVERIFY(f.open(QIODevice::WriteOnly));QVERIFY(f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner));f.write(QJsonDocument(value).toJson(QJsonDocument::Compact));}
private slots:
    void init(){qputenv("POWERCOMM_MAINTENANCE_BINDING",QByteArray(64,'f'));}
    void cleanup(){qunsetenv("POWERCOMM_MAINTENANCE_DIRECTORY");qunsetenv("POWERCOMM_MAINTENANCE_BINDING");}
    void disabledDoesNotProduceProof(){qunsetenv("POWERCOMM_MAINTENANCE_DIRECTORY");ProcessMaintenance m("Scada");QVERIFY(m.initialize());QVERIFY(!m.acceptRequest());QVERIFY(!m.complete(true));}
    void boundRequestAndDurableReceipt(){
        QTemporaryDir dir; qputenv("POWERCOMM_MAINTENANCE_DIRECTORY",dir.path().toUtf8());
        ProcessMaintenance m("Scada");QVERIFY(m.initialize());
        const auto capability=read(dir.filePath("capability.json"));
        QCOMPARE(capability["pid"].toInteger(),QCoreApplication::applicationPid());
        QJsonObject request{{"schemaVersion",1},{"pid",capability["pid"]},{"startTicks",capability["startTicks"]},
            {"nonce",QString(64,'a')},{"expiresUtc",QDateTime::currentSecsSinceEpoch()+30}};
        write(dir.filePath("request.json"),request);QVERIFY(m.acceptRequest());QVERIFY(m.complete(true));
        const auto receipt=read(dir.filePath("receipt.json"));QCOMPARE(receipt["nonce"],request["nonce"]);QVERIFY(receipt["drained"].toBool());
        QVERIFY(!(QFileInfo(dir.filePath("receipt.json")).permissions() & (QFileDevice::ReadGroup|QFileDevice::ReadOther)));
    }
    void staleIdentityAndExpiryRejected(){
        QTemporaryDir dir;qputenv("POWERCOMM_MAINTENANCE_DIRECTORY",dir.path().toUtf8());ProcessMaintenance m("Forward");QVERIFY(m.initialize());
        const auto cap=read(dir.filePath("capability.json"));
        QJsonObject request{{"schemaVersion",1},{"pid",cap["pid"]},{"startTicks","0"},{"nonce",QString(64,'a')},{"expiresUtc",QDateTime::currentSecsSinceEpoch()+30}};
        write(dir.filePath("request.json"),request);QVERIFY(!m.acceptRequest());
        request["startTicks"]=cap["startTicks"];request["expiresUtc"]=QDateTime::currentSecsSinceEpoch()-1;
        write(dir.filePath("request.json"),request);QVERIFY(!m.acceptRequest());QVERIFY(!m.complete(true));
    }
    void symlinkAndBroadDirectoryRejected(){
        QTemporaryDir dir;const auto target=dir.filePath("target");QVERIFY(QDir().mkdir(target));
        QFile::setPermissions(target,QFileDevice::ReadOwner|QFileDevice::WriteOwner|QFileDevice::ExeOwner|QFileDevice::ReadOther);
        qputenv("POWERCOMM_MAINTENANCE_DIRECTORY",target.toUtf8());ProcessMaintenance broad("Scada");QVERIFY(!broad.initialize());
        const auto link=dir.filePath("link");QVERIFY(QFile::link(target,link));
        qputenv("POWERCOMM_MAINTENANCE_DIRECTORY",link.toUtf8());ProcessMaintenance linked("Scada");QVERIFY(!linked.initialize());
    }
};
QTEST_GUILESS_MAIN(ProcessMaintenanceTests)
#include "test_process_maintenance.moc"
