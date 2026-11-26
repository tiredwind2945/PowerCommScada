#include "powercommscada/app/BusinessRuntimeProfile.h"
#include "powercommscada/app/DeploymentBusinessStore.h"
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
        QVERIFY(!profile->includesModule(u"realtime"));
        config.businessPresentation="forward";profile=loadBusinessRuntimeProfile(config,&error);
        QVERIFY(profile);QVERIFY(profile->selected());QVERIFY(!profile->fullScada());
        for(const auto &id:{u"alarm",u"equipment",u"screens",u"report",u"control",u"rules"})QVERIFY(!profile->includesModule(id));
        for(const auto &id:{u"identity",u"project",u"realtime",u"event",u"history",u"integration.forward"})QVERIFY(profile->includesModule(id));
        QVERIFY(profile->webModules().contains("points"));QVERIFY(!profile->webModules().contains("alarms"));QVERIFY(!profile->webModules().contains("history"));
        QVERIFY(!profile->includesModule(u"future.unregistered"));
        for(const auto &business:{"auxiliary","central"}){
            config.businessPresentation=business;profile=loadBusinessRuntimeProfile(config,&error);
            QVERIFY(profile);QVERIFY(profile->fullScada());QVERIFY(profile->includesModule(u"alarm"));
            QVERIFY(profile->webModules().contains("alarms"));
            QCOMPARE(profile->graphicalScreens(),QString(business)==u"central");
            QCOMPARE(profile->includesModule(u"screens"),profile->graphicalScreens());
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
        DeploymentBusinessStore store(dir.path(),"instance-1");DeploymentBusinessStore::Operation op;
        op.operationId="op-1";op.business="forward";op.actorId="actor-1";op.grantId="grant-1";op.sessionId="session-1";op.requestId="request-1";op.authzVersion="1";op.timeUtc="2026-11-15T00:00:00.000Z";
        QCOMPARE(store.write(op,[]{return true;}).status,DeploymentBusinessStore::Status::Ok);
        profile=loadBusinessRuntimeProfile(config,&error);QVERIFY(profile);QCOMPARE(profile->business,QString("forward"));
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
