#include "powercommscada/app/BusinessRuntimeProfile.h"
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace powercommscada::app;
class BusinessRuntimeProfileTest final : public QObject {
    Q_OBJECT
private slots:
    void profilesDoNotPromoteUnselectedOrForwardToFullScada() {
        AppConfig config; QString error;
        auto profile=loadBusinessRuntimeProfile(config,&error);
        QVERIFY(profile);QVERIFY(!profile->selected());QVERIFY(!profile->fullScada());
        QCOMPARE(profile->webModules(),QSet<QString>{"identity"});
        QCOMPARE(profile->runtimeModules(), (QStringList{"persistence","identity"}));
        config.businessPresentation="forward";profile=loadBusinessRuntimeProfile(config,&error);
        QVERIFY(profile);QVERIFY(profile->selected());QVERIFY(!profile->fullScada());
        QCOMPARE(profile->runtimeModules(), (QStringList{"persistence","identity","project","integration.powercore",
            "integration.forward","realtime","event","history","diagnostics"}));
        QVERIFY(profile->webModules().contains("points"));QVERIFY(!profile->webModules().contains("alarms"));QVERIFY(!profile->webModules().contains("history"));
        for(const auto &business:{"auxiliary","central"}){
            config.businessPresentation=business;profile=loadBusinessRuntimeProfile(config,&error);
            QVERIFY(profile);QVERIFY(profile->fullScada());
            QVERIFY(profile->webModules().contains("alarms"));
            QCOMPARE(profile->graphicalScreens(),QString(business)==u"central");
            QStringList expected{"persistence","identity","project","equipment","integration.powercore",
                "integration.forward","realtime","alarm","event","history","report","control","rules"};
            if (profile->graphicalScreens()) expected.append("screens");
            expected.append("diagnostics");
            QCOMPARE(profile->runtimeModules(),expected);
            QCOMPARE(profile->webModules().contains("screens"),profile->graphicalScreens());
            QVERIFY(profile->webModules().contains("equipment"));
        }
        config.businessPresentation="unexpected";QVERIFY(!loadBusinessRuntimeProfile(config,&error));
    }
    void trustedSelectionIsReadAtStartupAndDamageFailsClosed() {
#ifdef Q_OS_UNIX
        QTemporaryDir dir;QVERIFY(dir.isValid());
        const auto write=[&](const QString &name,const QByteArray &bytes){QFile f(dir.filePath(name));return f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(bytes)==bytes.size();};
        QVERIFY(write("state.lock",{}));
        QVERIFY(write("state.json",R"({"schemaVersion":1,"instanceId":"instance-1","business":"","version":"0","operations":[]})"));
        AppConfig config;config.businessSelection={dir.path(),"instance-1"};QString error;
        auto profile=loadBusinessRuntimeProfile(config,&error);QVERIFY(profile);QVERIFY(!profile->selected());
        QVERIFY(write("state.json", R"({
            "schemaVersion":1,"instanceId":"instance-1","business":"auxiliary","version":"2",
            "operations":[
                {"operationId":"op-1","business":"forward","actorId":"actor-1","grantId":"grant-1",
                 "sessionId":"session-1","requestId":"request-1","authzVersion":"1",
                 "timeUtc":"2026-11-15T00:00:00.000Z","expectedVersion":"0","resultVersion":"1"},
                {"operationId":"op-2","business":"auxiliary","actorId":"actor-1","grantId":"grant-1",
                 "sessionId":"session-1","requestId":"request-2","authzVersion":"1",
                 "timeUtc":"2026-11-19T00:00:00.000Z","expectedVersion":"1","resultVersion":"2"}
            ]})"));
        profile=loadBusinessRuntimeProfile(config,&error);QVERIFY(profile);QCOMPARE(profile->business,QString("auxiliary"));
        config.businessSelection.instanceId="other-instance";QVERIFY(!loadBusinessRuntimeProfile(config,&error));
        config.businessSelection.instanceId="instance-1";QVERIFY(write("state.json","{"));QVERIFY(!loadBusinessRuntimeProfile(config,&error));
        config.businessPresentation="central";profile=loadBusinessRuntimeProfile(config,&error);QVERIFY(profile);QVERIFY(profile->fullScada());
#else
        QSKIP("Private business storage is currently Unix-only");
#endif
    }
};
QTEST_GUILESS_MAIN(BusinessRuntimeProfileTest)
#include "test_business_runtime_profile.moc"
