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
using Business=app::DeploymentBusinessStore;
class InstanceStoreTests final: public QObject {
    Q_OBJECT
    Business::Operation operation() {
        Business::Operation op;op.operationId="switch-2";op.business="central";op.expectedVersion=1;
        op.actorId="builtin-admin";op.sessionId="session";op.grantId="iam-builtin-administrator";op.authzVersion="1";op.requestId="request";
        op.timeUtc=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);return op;
    }
private slots:
    void casReceiptAndPendingRuntimeFence() {
        QTemporaryDir dir;Store store(dir.path());QString error;QVERIFY(store.open(true,{},&error));QVERIFY(!store.select("forward","initial",&error).isEmpty());
        const auto initial=store.read();const auto id=initial["instanceId"].toString();QVERIFY(store.runtimeMatches(id,"forward","1"));
        auto op=operation();QCOMPARE(store.reselect(op,[]{return true;}).status,Business::Status::Ok);
        QVERIFY(!store.runtimeMatches(id,"forward","1"));QVERIFY(!store.runtimeMatches(id,"central","2"));
        QCOMPARE(store.reselect(op,[]{return true;}).status,Business::Status::Ok);
        op.actorId="other";QCOMPARE(store.reselect(op,[]{return true;}).status,Business::Status::DuplicateMismatch);
        op=operation();op.operationId="stale";QCOMPARE(store.reselect(op,[]{return true;}).status,Business::Status::Conflict);
        QVERIFY(store.complete("2"));QVERIFY(store.runtimeMatches(id,"central","2"));
        QVERIFY(!store.rollback("2","later-process-failure"));QCOMPARE(store.lookup("switch-2").operation->status,QString("completed"));
    }
    void authorizationChangeAbortsTransactionAndPostCommitUnknownKeepsReceipt() {
        QTemporaryDir dir;Store store(dir.path());QString error;QVERIFY(store.open(true,{},&error));store.select("forward","initial",&error);
        int checks=0;QCOMPARE(store.reselect(operation(),[&]{return ++checks<2;}).status,Business::Status::Denied);
        QCOMPARE(store.read()["version"].toString(),QString("1"));QCOMPARE(store.lookup("switch-2").status,Business::Status::NotFound);
        checks=0;QCOMPARE(store.reselect(operation(),[&]{return ++checks<3;}).status,Business::Status::Unknown);
        QCOMPARE(store.read()["version"].toString(),QString("2"));QCOMPARE(store.lookup("switch-2").operation->actorId,QString("builtin-admin"));
        QVERIFY(store.rollback("2","MYSQL_CONFIGURATION_REQUIRED"));const auto state=store.read();
        QCOMPARE(state["version"].toString(),QString("3"));QCOMPARE(state["business"].toString(),QString("forward"));
        QCOMPARE(state["operationStatus"].toString(),QString("failed"));QVERIFY(!store.rollback("2","again"));
    }
    void configurationFenceOutlivesDisconnectedHttpResponse() {
        QTemporaryDir dir;Store store(dir.path());QString error;QVERIFY(store.open(true,{},&error));store.select("forward","initial",&error);
        transport::QtHttpTransport http;app::installInstanceRequestFence(http,dir.path(),store.read()["instanceId"].toString(),"forward","1");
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
