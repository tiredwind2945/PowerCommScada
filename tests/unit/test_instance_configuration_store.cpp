#include "powercommscada/transport/BeastHttpTransport.h"
#include "powercommscada/app/InstanceConfigurationStore.h"
#include "powercommscada/app/InstanceRequestFence.h"
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPromise>
#include <QTemporaryDir>
#include <QTest>
using namespace powercommscada;
using Store=app::InstanceConfigurationStore;
class InstanceStoreTests final: public QObject {
    Q_OBJECT
private slots:
    void installedBusinessRemainsFixed() {
        QTemporaryDir dir;
        Store store(dir.path());
        QString error;
        QVERIFY(store.open(true, {}, &error));
        const auto initial = store.select("forward", "initial", &error);
        QVERIFY(!initial.isEmpty());
        QCOMPARE(store.select("forward", "initial", &error), initial);
        QVERIFY(store.select("central", "another", &error).isEmpty());
        QVERIFY(store.complete("1"));
        const auto id = initial["instanceId"].toString();
        QVERIFY(store.runtimeMatches(id, "forward", "1"));
        QVERIFY(!store.runtimeMatches(id, "central", "1"));
        QVERIFY(!store.runtimeMatches(id, "forward", "2"));
    }
    void rebuildFencesConfigurationUntilTerminalReceipt() {
        QTemporaryDir dir;
        Store store(dir.path());
        QString error;
        QVERIFY(store.open(true, {}, &error));
        const auto instance = store.select("auxiliary", "initial", &error);
        QVERIFY(!instance.isEmpty());
        QVERIFY(store.complete("1"));
        const auto id = instance.value("instanceId").toString();
        QVERIFY(store.runtimeMatches(id, "auxiliary", "1"));
        const QJsonObject operation{{"operationId", "rebuild-test"}, {"projectId", "default-project"}};
        QVERIFY(store.queueProjectRebuild(operation));
        QVERIFY(store.queueProjectRebuild(operation));
        QVERIFY(!store.queueProjectRebuild({{"operationId", "second-rebuild"}}));
        QVERIFY(!store.runtimeMatches(id, "auxiliary", "1"));
        QVERIFY(!store.advanceProjectRebuild("rebuild-test", "rebuilding", "completed"));
        QVERIFY(store.advanceProjectRebuild("rebuild-test", "accepted", "rebuilding"));
        Store restarted(dir.path());
        QVERIFY(restarted.open(false, {}, &error));
        QVERIFY(!restarted.runtimeMatches(id, "auxiliary", "1"));
        QVERIFY(restarted.advanceProjectRebuild("rebuild-test", "rebuilding", "database_cleared"));
        QVERIFY(!restarted.runtimeMatches(id, "auxiliary", "1"));
        QVERIFY(restarted.advanceProjectRebuild("rebuild-test", "database_cleared", "restarting"));
        QVERIFY(restarted.advanceProjectRebuild("rebuild-test", "restarting", "completed"));
        QVERIFY(restarted.runtimeMatches(id, "auxiliary", "1"));
    }
    void configurationFenceOutlivesDisconnectedHttpResponse() {
        QTemporaryDir dir;Store store(dir.path());QString error;QVERIFY(store.open(true,{},&error));store.select("forward","initial",&error);
        transport::BeastHttpTransport http(app::instanceRequestFence(dir.path(),store.read()["instanceId"].toString(),"forward","1"));
        auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();bool entered=false;
        http.addAsyncRoute("POST","/configuration",[&](const auto &){entered=true;return promise->future();});
        QVERIFY(http.listen("127.0.0.1",0,&error));QNetworkAccessManager network;
        auto *reply=network.post(QNetworkRequest(QUrl(QString("http://127.0.0.1:%1/configuration").arg(http.boundPort()))),QByteArray{});
        QTRY_VERIFY(entered);reply->abort();http.stop();QVERIFY(!store.configurationLock(true));
        promise->addResult(transport::HttpResponse::json({}));promise->finish();
        QTRY_VERIFY(bool(store.configurationLock(true)));reply->deleteLater();
    }
};
QTEST_GUILESS_MAIN(InstanceStoreTests)
#include "test_instance_configuration_store.moc"
