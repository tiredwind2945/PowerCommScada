#include <powercomm/network/NetworkRuntime.h>

#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QTest>
#include <QWebSocket>

#include <atomic>
#include <chrono>

namespace {
namespace net = powercomm::network;
using Reply = std::shared_ptr<net::Reply>;
using Task = std::function<void()>;

net::ListenerOptions optionsFor(QObject &owner)
{
    net::ListenerOptions options;
    options.limits.threads = 2;
    options.post = [&owner](Task action) {
        QMetaObject::invokeMethod(&owner, std::move(action), Qt::QueuedConnection);
    };
    options.error = [](int status, std::string code) {
        return net::HttpResponse{status, "text/plain", std::move(code), {}};
    };
    return options;
}

// Each request has its own socket, without client pooling or automatic retries.
class Client : public QTcpSocket
{
public:
    explicit Client(quint16 port, QByteArray body = {}, bool chunked = false)
    {
        connect(this, &QTcpSocket::readyRead, this, [this] { wire += readAll(); });
        connect(this, &QTcpSocket::connected, this, [this, body = std::move(body), chunked] {
            write("POST / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n");
            if (chunked) {
                write("Transfer-Encoding: chunked\r\n\r\n" + QByteArray::number(body.size(), 16)
                      + "\r\n" + body + "\r\n0\r\n\r\n");
            } else {
                write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            }
        });
        connectToHost(QHostAddress::LocalHost, port);
    }

    QByteArray wire;
};
}

class TestNetworkRuntime final : public QObject
{
    Q_OBJECT
private slots:
    void stoppedGenerationDropsQueuedDispatch();
    void pendingAndAbandonedReplies();
    void concurrentBodyBudget();
    void sharedResponseRetainsBinaryData();
    void progressExtendsIdleDeadline();
    void idleConnectionReleasesCapacity();
    void webSocketLifetimeReleasesSlot();
    void webSocketDrainsBurstInOrder();
    void terminalNoticeDropsUnstartedFrames_data();
    void terminalNoticeDropsUnstartedFrames();
    void terminalNoticeTimesOutWithUnresponsivePeer_data();
    void terminalNoticeTimesOutWithUnresponsivePeer();
    void revokeQueuedWebSocketWrites();
};

void TestNetworkRuntime::stoppedGenerationDropsQueuedDispatch()
{
    QObject owner;
    Task paused;
    int requests = 0;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.post = [&](Task callback) {
        QMetaObject::invokeMethod(&owner, [&, task = std::move(callback)]() mutable {
            paused = std::move(task);
        }, Qt::QueuedConnection);
    };
    options.request = [&](const auto &, Reply reply) {
        ++requests;
        reply->send({200, "text/plain", "current", {}});
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    const auto port = server.boundPort();
    QVERIFY(port != 0);
    QVERIFY(!server.listen("127.0.0.1", 0, options, error));
    QCOMPARE(server.boundPort(), port);
    Client old(port, "queued");
    QTRY_VERIFY(bool(paused));
    QCOMPARE(server.metrics().requests, 1u);
    server.stop();
    server.stop();
    QCOMPARE(server.boundPort(), 0);
    QCOMPARE(server.metrics().activeHttp, 0u);

    options.post = optionsFor(owner).post;
    QVERIFY2(server.listen("127.0.0.1", port, options, error), error.c_str());
    paused(); // The old application's queue is still reachable after rebind.
    QCOMPARE(requests, 0);
    QCOMPARE(server.metrics().requests, 0u);
    Client current(port);
    QTRY_VERIFY(current.wire.endsWith("current"));
    QCOMPARE(requests, 1);
    QVERIFY(old.wire.isEmpty());
}

void TestNetworkRuntime::pendingAndAbandonedReplies()
{
    QObject owner;
    Reply late;
    {
        net::NetworkRuntime server;
        auto options = optionsFor(owner);
        options.request = [&](const net::HttpRequest &request, Reply reply) {
            if (request.body == "pending") late = std::move(reply);
            // Dropping a live Reply must terminate the corresponding session.
        };
        std::string error;
        QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
        Client abandoned(server.boundPort(), "abandoned");
        QTRY_COMPARE(server.metrics().disconnected, 1u);
        QTRY_COMPARE(server.metrics().inFlightBytes, 0u);
        Client pending(server.boundPort(), "pending");
        QTRY_VERIFY(late && late->active());
        server.stop();
        QCOMPARE(server.metrics().disconnected, 2u);
        QVERIFY(!late->active());
    }
    QVERIFY(!late->send({}));
    QVERIFY(!late->upgrade({}));
    late.reset();
}

void TestNetworkRuntime::concurrentBodyBudget()
{
    QObject owner;
    Reply held;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.limits.inFlightBytes = 4;
    options.request = [&](const net::HttpRequest &request, Reply reply) {
        if (request.body == "hold") held = std::move(reply);
        else reply->send({200, "text/plain", request.body, {}});
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    Client first(server.boundPort(), "hold");
    QTRY_VERIFY(held && held->active());
    QCOMPARE(server.metrics().inFlightBytes, 4u);
    for (bool chunked : {false, true}) {
        Client excess(server.boundPort(), "x", chunked);
        QTRY_VERIFY(excess.wire.endsWith("QUEUE_FULL"));
        QVERIFY(excess.wire.startsWith("HTTP/1.1 503 "));
        QCOMPARE(server.metrics().inFlightBytes, 4u);
    }
    QCOMPARE(server.metrics().requests, 1u);
    QCOMPARE(server.metrics().rejected, 2u);
    QVERIFY(held->send({200, "text/plain", "done", {}}));
    QVERIFY(!held->send({}));
    // Keeping a consumed Reply must not pin the payload budget.
    QTRY_VERIFY(first.wire.endsWith("done"));
    QTRY_COMPARE(server.metrics().inFlightBytes, 0u);
    Client last(server.boundPort(), "next", true);
    QTRY_VERIFY(last.wire.endsWith("next"));
    QTRY_COMPARE(server.metrics().disconnected, 4u);
    const auto counters = server.metrics();
    QCOMPARE(counters.requests, 2u);
    QVERIFY(counters.peakHttp >= 2);
    QVERIFY(counters.bytesRead > 0 && counters.bytesWritten > 0);
    QVERIFY(counters.p50Ms <= counters.p95Ms && counters.p95Ms <= counters.p99Ms);
    QCOMPARE(counters.queuedBytes, 0u);
}

void TestNetworkRuntime::sharedResponseRetainsBinaryData()
{
    QObject owner;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    std::weak_ptr<const QByteArray> retained;
    const QByteArray original = QByteArray(256 * 1024, 'x') + QByteArray("\0end", 4);
    options.request = [&](const auto &, Reply reply) {
        auto storage = std::make_shared<const QByteArray>(original);
        retained = storage;
        net::SharedBytes bytes(storage);
        QCOMPARE(bytes.data() == original.constData(), true);
        storage.reset();
        QVERIFY(!retained.expired());
        QVERIFY(reply->send({200, "application/octet-stream", std::move(bytes), {}}));
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    Client client(server.boundPort());
    QTRY_VERIFY(client.wire.endsWith(original));
    QTRY_VERIFY(retained.expired());
    QCOMPARE(server.metrics().peakQueuedBytes, quint64(original.size()));
    QCOMPARE(server.metrics().queuedBytes, 0u);
}

void TestNetworkRuntime::progressExtendsIdleDeadline()
{
    QObject owner;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.limits.idle = std::chrono::seconds(1);
    options.request = [](const auto &request, Reply reply) {
        reply->send({200, "text/plain", request.body, {}});
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, server.boundPort());
    QTRY_COMPARE(client.state(), QAbstractSocket::ConnectedState);
    client.write("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 3\r\n\r\na");
    QTRY_COMPARE(server.metrics().inFlightBytes, 3u);
    QTest::qWait(600);
    client.write("b");
    QTest::qWait(600); // beyond the first wait, still within the refreshed one
    client.write("c");
    QTRY_VERIFY(client.peek(client.bytesAvailable()).endsWith("abc"));
    QCOMPARE(server.metrics().timeouts, 0u);
    QTRY_COMPARE(server.metrics().timeouts, 1u); // idle keep-alive
}

void TestNetworkRuntime::idleConnectionReleasesCapacity()
{
    QObject owner;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.limits.maxHttp = 1;
    options.limits.idle = std::chrono::seconds(1);
    options.request = [](const auto &, Reply reply) { reply->send({200, "text/plain", "ok", {}}); };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    QTcpSocket partial;
    partial.connectToHost(QHostAddress::LocalHost, server.boundPort());
    QTRY_COMPARE(partial.state(), QAbstractSocket::ConnectedState);
    partial.write("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 4\r\n\r\na");
    QTRY_COMPARE(server.metrics().inFlightBytes, 4u);
    Client excess(server.boundPort());
    QTRY_COMPARE(server.metrics().rejected, 1u);
    QTRY_COMPARE(server.metrics().timeouts, 1u);
    QTRY_COMPARE(server.metrics().inFlightBytes, 0u);
    QCOMPARE(server.metrics().requests, 0u);
    Client accepted(server.boundPort());
    QTRY_VERIFY(accepted.wire.endsWith("ok"));
    QCOMPARE(server.metrics().peakHttp, 1u);
}

void TestNetworkRuntime::webSocketLifetimeReleasesSlot()
{
    QObject owner;
    std::shared_ptr<net::WebSocket> peer;
    int disconnected = 0;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.limits.maxWebSockets = 1;
    options.request = [&](const auto &, Reply reply) {
        net::WebSocketCallbacks callbacks;
        callbacks.lifetime = std::chrono::seconds(1);
        callbacks.opened = [&](auto connection) { peer = std::move(connection); };
        callbacks.disconnected = [&] { ++disconnected; };
        reply->upgrade(std::move(callbacks));
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    QWebSocket client;
    client.open(QUrl(QString("ws://127.0.0.1:%1/events").arg(server.boundPort())));
    QTRY_VERIFY(peer && client.state() == QAbstractSocket::ConnectedState);
    QTRY_COMPARE(disconnected, 1);
    QCOMPARE(server.metrics().activeWebSockets, 0u);
    QVERIFY(!peer->sendText("expired"));
    QCOMPARE(peer->queuedBytes(), 0u);
}

void TestNetworkRuntime::webSocketDrainsBurstInOrder()
{
    QObject owner;
    std::shared_ptr<net::WebSocket> peer;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.request = [&](const auto &, Reply reply) {
        net::WebSocketCallbacks callbacks;
        callbacks.opened = [&](auto connection) { peer = std::move(connection); };
        reply->upgrade(std::move(callbacks));
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    QWebSocket client;
    QSignalSpy messages(&client, &QWebSocket::textMessageReceived);
    client.open(QUrl(QString("ws://127.0.0.1:%1/events").arg(server.boundPort())));
    QTRY_VERIFY(peer && client.state() == QAbstractSocket::ConnectedState);
    for (int i = 0; i < 64; ++i)
        QVERIFY(peer->sendText(net::SharedBytes(std::make_shared<const QByteArray>(QByteArray::number(i)))));
    QTRY_COMPARE(messages.size(), 64);
    for (int i = 0; i < 64; ++i)
        QCOMPARE(messages[i][0].toString(), QString::number(i));
    QTRY_COMPARE(peer->queuedBytes(), 0u);
    QVERIFY(peer->sendText("next"));
    QTRY_COMPARE(messages.size(), 65);
    QCOMPARE(messages.last()[0].toString(), QString("next"));
}

void TestNetworkRuntime::terminalNoticeDropsUnstartedFrames_data()
{
    QTest::addColumn<bool>("revoke");
    QTest::addColumn<int>("limit");
    QTest::addColumn<int>("expectedCount");
    QTest::newRow("replace full queue") << false << 8 << 1;
    QTest::newRow("revocation overrides notice") << true << 8 << 0;
    QTest::newRow("endpoint budget too small") << false << 3 << 0;
}

void TestNetworkRuntime::terminalNoticeDropsUnstartedFrames()
{
    QFETCH(bool, revoke);
    QFETCH(int, limit);
    QFETCH(int, expectedCount);
    QObject owner;
    QSemaphore resume;
    std::atomic_bool pauseNext{false};
    std::shared_ptr<net::WebSocket> peer;
    net::NetworkRuntime server;
    const auto release = qScopeGuard([&] { resume.release(); });
    auto options = optionsFor(owner);
    options.limits.threads = 1;
    options.limits.maxQueuedMessages = 2;
    options.post = [&, post = options.post](Task action) {
        const bool pause = pauseNext.exchange(false);
        post(std::move(action));
        if (pause) resume.tryAcquire(1, 10000);
    };
    options.request = [&](const auto &, Reply reply) {
        net::WebSocketCallbacks callbacks;
        callbacks.maxQueuedBytes = 8;
        callbacks.opened = [&](auto connection) { peer = std::move(connection); };
        pauseNext = true;
        reply->upgrade(std::move(callbacks));
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    QWebSocket client;
    QSignalSpy frames(&client, &QWebSocket::textMessageReceived);
    client.open(QUrl(QString("ws://127.0.0.1:%1/events").arg(server.boundPort())));
    QTRY_VERIFY(peer && client.state() == QAbstractSocket::ConnectedState);
    QVERIFY(peer->sendText("old1"));
    QVERIFY(peer->sendText("old2"));
    QVERIFY(!peer->sendText("x"));
    peer->closeWithText("sync", limit);
    peer->closeWithText("again", limit);
    QVERIFY(!peer->sendText("more"));
    if (revoke) peer->abort();
    QCOMPARE(peer->queuedBytes(), std::size_t(4 * expectedCount));
    QCOMPARE(server.metrics().peakQueuedBytes, 8u);
    resume.release();
    QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(frames.size(), expectedCount);
    if (expectedCount) {
        QCOMPARE(frames.front()[0].toString(), QString("sync"));
        QCOMPARE(client.closeCode(), QWebSocketProtocol::CloseCodeNormal);
    }
    QTRY_COMPARE(server.metrics().activeWebSockets, 0u);
    QCOMPARE(server.metrics().queuedBytes, 0u);
}

void TestNetworkRuntime::terminalNoticeTimesOutWithUnresponsivePeer_data()
{
    QTest::addColumn<bool>("blockWrite");
    QTest::newRow("waiting for close confirmation") << false;
    QTest::newRow("blocked in-flight write") << true;
}

void TestNetworkRuntime::terminalNoticeTimesOutWithUnresponsivePeer()
{
    QFETCH(bool, blockWrite);
    constexpr std::size_t large = 16 * 1024 * 1024;
    QObject owner;
    std::shared_ptr<net::WebSocket> peer;
    net::NetworkRuntime server;
    auto options = optionsFor(owner);
    options.request = [&](const auto &, Reply reply) {
        net::WebSocketCallbacks callbacks;
        callbacks.maxQueuedBytes = large + 8;
        callbacks.opened = [&](auto connection) { peer = std::move(connection); };
        reply->upgrade(std::move(callbacks));
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    // A raw client never replies to the close handshake.
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, server.boundPort());
    QTRY_COMPARE(client.state(), QAbstractSocket::ConnectedState);
    client.write("GET /events HTTP/1.1\r\nHost: localhost\r\nConnection: Upgrade\r\n"
                 "Upgrade: websocket\r\nSec-WebSocket-Version: 13\r\n"
                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n");
    QTRY_VERIFY(peer && client.peek(client.bytesAvailable()).contains("\r\n\r\n"));
    client.readAll();
    if (blockWrite) {
        // Stop draining after the first byte. The partially sent frame must
        // remain charged; only the second (not yet started) frame is replaced.
        client.setReadBufferSize(1);
        client.setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, 16384);
        QVERIFY(peer->sendText(std::string(large, 'a')));
        QTRY_VERIFY(client.bytesAvailable() > 0);
        QCOMPARE(peer->queuedBytes(), large);
        QVERIFY(peer->sendText("outdated"));
        peer->closeWithText("sync", large + 8);
        QCOMPARE(peer->queuedBytes(), large + 4);
    } else {
        peer->closeWithText("sync", 8);
    }
    QTRY_COMPARE_WITH_TIMEOUT(server.metrics().timeouts, 1u, 2000);
    QTRY_COMPARE(server.metrics().activeWebSockets, 0u);
    QCOMPARE(server.metrics().queuedBytes, 0u);
    if (!blockWrite) QVERIFY(client.readAll().contains("sync"));
}

void TestNetworkRuntime::revokeQueuedWebSocketWrites()
{
    QObject owner;
    QSemaphore resume;
    std::atomic_bool pauseNext{false};
    std::shared_ptr<net::WebSocket> peer;
    int disconnected = 0;
    net::NetworkRuntime server;
    const auto release = qScopeGuard([&] { resume.release(); });
    auto options = optionsFor(owner);
    options.limits.threads = 1;
    options.limits.maxQueuedMessages = 2;
    // Hold the sole worker after posting "opened" so that local TCP buffering
    // and the OS scheduler cannot drain frames before the capacity checks.
    options.post = [&, post = options.post](Task task) {
        const bool pause = pauseNext.exchange(false);
        post(std::move(task));
        if (pause) resume.tryAcquire(1, 10000);
    };
    options.request = [&](const auto &, Reply reply) {
        net::WebSocketCallbacks callbacks;
        callbacks.maxQueuedBytes = 8;
        callbacks.opened = [&](auto connection) { peer = std::move(connection); };
        callbacks.disconnected = [&] { ++disconnected; };
        pauseNext = true;
        reply->upgrade(std::move(callbacks));
    };
    std::string error;
    QVERIFY2(server.listen("127.0.0.1", 0, options, error), error.c_str());
    QWebSocket client;
    QSignalSpy messages(&client, &QWebSocket::textMessageReceived);
    client.open(QUrl(QString("ws://127.0.0.1:%1/events").arg(server.boundPort())));
    QTRY_VERIFY(peer && client.state() == QAbstractSocket::ConnectedState);
    QCOMPARE(server.metrics().activeWebSockets, 1u);
    QCOMPARE(server.metrics().activeHttp, 0u);
    QVERIFY(peer->sendText("first"));
    QVERIFY(!peer->sendText("four")); // exceeds eight bytes
    QVERIFY(peer->sendText("x"));
    QVERIFY(!peer->sendText("y")); // third message
    QCOMPARE(peer->queuedBytes(), 6u);
    QCOMPARE(server.metrics().peakQueuedBytes, 6u);
    QCOMPARE(server.metrics().rejected, 2u);
    peer->abort();
    QVERIFY(!peer->sendText("later"));
    QCOMPARE(peer->queuedBytes(), 0u);
    QCOMPARE(server.metrics().queuedBytes, 0u);
    resume.release();
    QTRY_COMPARE(disconnected, 1);
    QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(server.metrics().activeWebSockets, 0u);
    QCOMPARE(server.metrics().peakWebSockets, 1u);
    QCOMPARE(messages.size(), 0);
}

QTEST_GUILESS_MAIN(TestNetworkRuntime)
#include "test_network_runtime.moc"
