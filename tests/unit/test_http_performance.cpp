#include "powercommscada/app/HttpPerformanceMonitor.h"
#include "powercommscada/transport/IHttpTransport.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include <QTest>
#include <QPromise>
#include <QJsonDocument>
#include <stdexcept>
using namespace powercommscada;
using Monitor=app::HttpPerformanceMonitor;
namespace {
class Transport final:public transport::IHttpTransport {
public:
 Handler sync;AsyncHandler async;WebSocketGuard guard;
 bool listen(const QString &,quint16,QString *)override{return true;}void stop()override{}quint16 boundPort()const override{return 0;}
 void addRoute(const QString &,const QString &,Handler h)override{sync=std::move(h);}
 void addAsyncRoute(const QString &,const QString &,AsyncHandler h)override{async=std::move(h);}
 void addWebSocketRoute(const QString &,WebSocketGuard g,WebSocketHandler)override{guard=std::move(g);}
};
}
class TestHttpPerformance:public QObject {
 Q_OBJECT
private slots:
 void networkSamplesAreSeparateAndScopedToOneListener(){
    QJsonObject sample{{"networkRequests", "0"}};
    Monitor monitor([&]{ return sample; });
    monitor.networkStarted();
    QVERIFY(monitor.take(true).isEmpty());
    sample.insert("networkRequests", "7");
    sample.insert("networkResyncRequired", "1");
    sample.insert("networkPeakWebSockets", "2");
    sample.insert("networkApplicationWaitUs", "360");
    QVERIFY(monitor.take(false).isEmpty());
    auto rows = monitor.take(true);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.front().action, "performance.network.window");
    QCOMPARE(rows.front().details, sample);
    identity::audit::PreparedAuditEvent prepared;
    QVERIFY(identity::audit::AuditWriter::prepare(rows.front(), &prepared));
    QVERIFY(monitor.take(true).isEmpty());
    const auto generation = rows.front().context.sourceId;
    sample = {{"networkRequests", "0"}};
    monitor.networkStarted();
    sample.insert("networkRequests", "1");
    rows = monitor.take(true);
    QCOMPARE(rows.size(), 1);
    QVERIFY(rows.front().context.sourceId != generation);
 }
 void histogramAndSafeEvidence(){
    Monitor m;const auto id=QString("11111111-1111-4111-8111-111111111111");
    m.observe("GET","/api/v1/test",id,200,1);m.observe("GET","/api/v1/test",id,403,6);
    m.observe("POST","/api/v1/test","credential-not-a-uuid",500,1000);m.observe("GET","/api/v1/test",id,200,2400);
    auto rows=m.take(true);QCOMPARE(rows.size(),3);const auto d=rows.last().details;
    QCOMPARE(d["requestCount"],QJsonValue("4"));QCOMPARE(d["errorCount"],QJsonValue("1"));QCOMPARE(d["deniedCount"],QJsonValue("1"));
    QCOMPARE(d["p50UpperMs"].toInt(),10);QCOMPARE(d["p95UpperMs"].toInt(),2500);QCOMPARE(d["meanDurationMs"].toInt(),851);
    for(auto &e:rows){identity::audit::PreparedAuditEvent p;QVERIFY(identity::audit::AuditWriter::prepare(e,&p));QVERIFY(identity::audit::auditCategories(e.action).contains("performance"));}
    QVERIFY(!QJsonDocument(identity::audit::encodeAuditContext(rows[0].context)).toJson().contains("credential"));
    QVERIFY(m.take(true).isEmpty());
 }
 void slowRateBoundIsPerWindowAndClippingIsVisible(){
    Monitor m;for(int i=0;i<22;++i)m.observe("GET","/api/v1/test",{},200,1000);
    QCOMPARE(m.take(false).size(),20);for(int i=0;i<10;++i)m.observe("GET","/api/v1/test",{},200,1000);
    auto rows=m.take(true);QCOMPARE(rows.size(),1);QCOMPARE(rows[0].details["suppressedCount"],QJsonValue("12"));
    m.observe("GET","/api/v1/test",{},200,Monitor::MaximumDurationMs+1);rows=m.take(true);QCOMPARE(rows.size(),2);
    QCOMPARE(rows.last().details["durationCappedCount"],QJsonValue("1"));QCOMPARE(rows.last().details["p99UpperMs"].toInteger(),qint64(Monitor::MaximumDurationMs));
 }
 void sampleBudgetExclusionAndNonApiDoNotGrowState(){
    Monitor m;const QString id="11111111-1111-4111-8111-111111111111";
    m.observe("GET","/api/v1/health",{},200,1000);m.observe("GET","/assets/chunk.js",{},200,1000);m.observe("GET","/api/secret?token=x",{},200,1000);
    QVERIFY(m.take(true).isEmpty());
    for(quint64 i=0;i<Monitor::MaximumSamples+1;++i)m.observe("GET","/api/v1/test",id,200,1);
    auto rows=m.take(true);QCOMPARE(rows.size(),1);QCOMPARE(rows.last().details["requestCount"],QJsonValue(QString::number(Monitor::MaximumSamples)));
    QCOMPARE(rows.last().details["excludedCount"],QJsonValue("1"));
 }
 void asyncMeasuresCompletionUsesRegisteredRouteAndPreservesResponse(){
    auto transport=std::make_unique<Transport>();auto *raw=transport.get();auto monitor=std::make_shared<Monitor>();
    auto wrapped=app::observeHttpPerformance(std::move(transport),monitor);
    QPromise<transport::HttpResponse> promise;promise.start();
    wrapped->addAsyncRoute("POST","/api/v1/registered",[&](const auto &){return promise.future();});
    transport::HttpRequest request;request.path="/private/path";request.query="token=secret";request.body="password=secret";request.requestId="secret-token";
    auto future=raw->async(request);QVERIFY(!future.isFinished());QVERIFY(monitor->take(false).isEmpty());QTest::qWait(1010);
    promise.addResult(transport::HttpResponse::json({{"answer",42}},503));promise.finish();future.waitForFinished();
    QCOMPARE(future.result().status,503);QVERIFY(future.result().body.contains("42"));
    auto rows=monitor->take(true);QCOMPARE(rows.size(),2);QCOMPARE(rows[0].details["requestRoute"],QJsonValue("/api/v1/registered"));
    const auto bytes=identity::audit::AuditWriter::canonicalPayload("test-id",rows[0]);QVERIFY(!bytes.contains("secret"));QVERIFY(!bytes.contains("private/path"));
 }
 void syncFailureAndAsyncExceptionAreObserved(){
    auto transport=std::make_unique<Transport>();auto *raw=transport.get();auto monitor=std::make_shared<Monitor>();
    auto wrapped=app::observeHttpPerformance(std::move(transport),monitor);
    wrapped->addRoute("GET","/api/v1/test",[](const auto &)->transport::HttpResponse {throw std::runtime_error("private diagnostic");});
    QVERIFY_EXCEPTION_THROWN(raw->sync({}),std::runtime_error);
    QPromise<transport::HttpResponse> promise;promise.start();
    wrapped->addAsyncRoute("GET","/api/v1/test",[&](const auto &){return promise.future();});auto future=raw->async({});
    promise.setException(std::make_exception_ptr(std::runtime_error("private diagnostic")));promise.finish();future.waitForFinished();
    QCOMPARE(future.result().status,503);QVERIFY(!future.result().body.contains("private"));
    QVERIFY(future.result().body.contains("SERVICE_UNAVAILABLE"));
    auto rows=monitor->take(true);QCOMPARE(rows.last().details["errorCount"],QJsonValue("2"));
 }
 void asyncCancellationKeepsUnavailableSemantics(){
    auto transport=std::make_unique<Transport>();auto *raw=transport.get();auto monitor=std::make_shared<Monitor>();
    auto wrapped=app::observeHttpPerformance(std::move(transport),monitor);QPromise<transport::HttpResponse> promise;promise.start();
    wrapped->addAsyncRoute("POST","/api/v1/test",[&](const auto &){return promise.future();});
    auto future=raw->async({});promise.future().cancel();promise.finish();future.waitForFinished();
    QCOMPARE(future.result().status,503);QCOMPARE(monitor->take(true).last().details["errorCount"],QJsonValue("1"));
 }
 void classificationIsMultiTagAndUnknownIsVisible(){
    using namespace identity::audit;
    QCOMPARE(auditCategories(u"iam.role.update"),QStringList({"operation","security"}));
    QCOMPARE(auditCategories(u"alarm.ack"),QStringList({"operation","event"}));
    QCOMPARE(auditCategories(u"forward.connection.journal"),QStringList({"network","system"}));
    QCOMPARE(auditCategories(u"vendor.future.action"),QStringList({"system"}));
    QCOMPARE(auditLevel(u"task.queue.rejected",u"failed"),QString("warning"));
    QCOMPARE(auditLevel(u"performance.http.slow",u"failed"),QString("error"));
    QCOMPARE(auditLevel(u"performance.http.slow",u"success"),QString("warning"));
 }
};
QTEST_GUILESS_MAIN(TestHttpPerformance)
#include "test_http_performance.moc"
