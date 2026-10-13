#include "forwardhandshake.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <algorithm>

using namespace PowerCommForwarder::Scada;

namespace {

ForwardHello managedHello()
{
    ForwardHello hello;
    hello.nodeId = QStringLiteral("node");
    hello.instanceId = QStringLiteral("instance");
    hello.machineIdentityId = QStringLiteral("machine");
    hello.mode = ForwardMode::Managed;
    hello.maxBatchBytes = 4096;
    hello.capabilities = {QStringLiteral("configFirstApply")};
    return hello;
}

ForwardWelcome welcomeFor(const ForwardHello &hello)
{
    ForwardWelcome welcome;
    welcome.nodeId = hello.nodeId;
    welcome.instanceId = hello.instanceId;
    welcome.sessionEpoch = 1;
    welcome.maxBatchBytes = hello.maxBatchBytes;
    welcome.expectedConfigRevisions = {
        {QStringLiteral("project"), QStringLiteral("revision")}};
    return welcome;
}

QJsonObject welcomeObject(const ForwardWelcome &welcome)
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ForwardWelcome")},
        {QStringLiteral("nodeId"), welcome.nodeId},
        {QStringLiteral("instanceId"), welcome.instanceId},
        {QStringLiteral("sessionEpoch"), QString::number(welcome.sessionEpoch)},
        {QStringLiteral("managementAuthority"), QStringLiteral("scada")},
        {QStringLiteral("maxBatchBytes"), welcome.maxBatchBytes},
        {QStringLiteral("projects"), QJsonArray{QJsonObject{
            {QStringLiteral("projectId"), QStringLiteral("project")},
            {QStringLiteral("expectedConfigRevision"), QStringLiteral("revision")}}}},
    };
}

QJsonArray capabilitiesArray(const QSet<QString> &capabilities)
{
    QStringList names = capabilities.values();
    std::sort(names.begin(), names.end());
    QJsonArray result;
    for (const QString &name : names) result.append(name);
    return result;
}

bool decode(const QJsonObject &object, ForwardWelcome *welcome)
{
    return ForwardHandshakeCodec::decodeWelcome(
        QJsonDocument(object).toJson(QJsonDocument::Compact), welcome);
}

} // namespace

class CapabilityNegotiationTests final : public QObject
{
    Q_OBJECT

private slots:
    void explicitNegotiationRequiresBothMarkers_data();
    void explicitNegotiationRequiresBothMarkers();
    void decodedCapabilitiesStillRequireBothMarkers_data();
    void decodedCapabilitiesStillRequireBothMarkers();
    void legacyWelcomeKeepsManagedHandshake_data();
    void legacyWelcomeKeepsManagedHandshake();
    void negotiatedWelcomeKeepsIdentityAndCapacityChecks();
    void negotiatedWelcomeKeepsVersionAndAuthorityChecks_data();
    void negotiatedWelcomeKeepsVersionAndAuthorityChecks();
};

void CapabilityNegotiationTests::explicitNegotiationRequiresBothMarkers_data()
{
    QTest::addColumn<QSet<QString>>("advertised");
    QTest::addColumn<QSet<QString>>("negotiated");
    QTest::addColumn<bool>("accepted");

    const QString marker = QStringLiteral("capabilityNegotiationV1");
    QTest::newRow("marker-only") << QSet<QString>{marker}
                                  << QSet<QString>{marker} << true;
    for (const QString &extension : {
             QStringLiteral("iec61850ResourcesV1"),
             QStringLiteral("iec61850DataV1"),
             QStringLiteral("alarmRecoveryAnchorV1"),
             QStringLiteral("controlSimulationV1")}) {
        const QByteArray name = extension.toUtf8();
        QTest::newRow((name + "-both-opt-in").constData())
            << QSet<QString>{marker, extension}
            << QSet<QString>{marker, extension} << true;
        QTest::newRow((name + "-missing-hello-marker").constData())
            << QSet<QString>{extension}
            << QSet<QString>{marker, extension} << false;
        QTest::newRow((name + "-missing-welcome-marker").constData())
            << QSet<QString>{marker, extension}
            << QSet<QString>{extension} << false;
        QTest::newRow((name + "-missing-both-markers").constData())
            << QSet<QString>{extension}
            << QSet<QString>{extension} << false;
        QTest::newRow((name + "-not-advertised").constData())
            << QSet<QString>{marker}
            << QSet<QString>{marker, extension} << false;
    }
    QTest::newRow("welcome-can-negotiate-subset")
        << QSet<QString>{marker, QStringLiteral("iec61850DataV1"),
                         QStringLiteral("alarmRecoveryAnchorV1")}
        << QSet<QString>{marker, QStringLiteral("alarmRecoveryAnchorV1")} << true;
    QTest::newRow("unadvertised-unknown-capability")
        << QSet<QString>{marker}
        << QSet<QString>{marker, QStringLiteral("futureExtensionV1")} << false;
}

void CapabilityNegotiationTests::explicitNegotiationRequiresBothMarkers()
{
    QFETCH(QSet<QString>, advertised);
    QFETCH(QSet<QString>, negotiated);
    QFETCH(bool, accepted);

    auto hello = managedHello();
    hello.capabilities.unite(advertised);
    auto welcome = welcomeFor(hello);
    welcome.negotiatedCapabilities = negotiated;
    QCOMPARE(ForwardHandshakeCodec::matchesHello(hello, welcome), accepted);
}

void CapabilityNegotiationTests::decodedCapabilitiesStillRequireBothMarkers_data()
{
    QTest::addColumn<bool>("helloMarker");
    QTest::addColumn<bool>("welcomeMarker");
    QTest::newRow("both-markers") << true << true;
    QTest::newRow("missing-hello-marker") << false << true;
    QTest::newRow("missing-welcome-marker") << true << false;
    QTest::newRow("missing-both-markers") << false << false;
}

void CapabilityNegotiationTests::decodedCapabilitiesStillRequireBothMarkers()
{
    QFETCH(bool, helloMarker);
    QFETCH(bool, welcomeMarker);

    auto hello = managedHello();
    hello.capabilities.insert(QStringLiteral("alarmRecoveryAnchorV1"));
    if (helloMarker)
        hello.capabilities.insert(QStringLiteral("capabilityNegotiationV1"));
    auto object = welcomeObject(welcomeFor(hello));
    QSet<QString> negotiated{QStringLiteral("alarmRecoveryAnchorV1")};
    if (welcomeMarker)
        negotiated.insert(QStringLiteral("capabilityNegotiationV1"));
    object.insert(QStringLiteral("negotiatedCapabilities"),
                  capabilitiesArray(negotiated));

    ForwardWelcome welcome;
    QVERIFY(decode(object, &welcome));
    QCOMPARE(welcome.negotiatedCapabilities, negotiated);
    QCOMPARE(ForwardHandshakeCodec::matchesHello(hello, welcome),
             helloMarker && welcomeMarker);
}

void CapabilityNegotiationTests::legacyWelcomeKeepsManagedHandshake_data()
{
    QTest::addColumn<bool>("helloMarker");
    QTest::addColumn<bool>("explicitEmptySet");
    QTest::newRow("legacy-hello-omitted-set") << false << false;
    QTest::newRow("legacy-hello-empty-set") << false << true;
    QTest::newRow("new-hello-omitted-set") << true << false;
    QTest::newRow("new-hello-empty-set") << true << true;
}

void CapabilityNegotiationTests::legacyWelcomeKeepsManagedHandshake()
{
    QFETCH(bool, helloMarker);
    QFETCH(bool, explicitEmptySet);

    auto hello = managedHello();
    if (helloMarker) {
        hello.capabilities.insert(QStringLiteral("capabilityNegotiationV1"));
        hello.capabilities.insert(QStringLiteral("alarmRecoveryAnchorV1"));
    }
    auto object = welcomeObject(welcomeFor(hello));
    if (explicitEmptySet)
        object.insert(QStringLiteral("negotiatedCapabilities"), QJsonArray{});

    // Reusing the output must not retain extensions from an earlier session.
    auto welcome = welcomeFor(hello);
    welcome.negotiatedCapabilities = {
        QStringLiteral("capabilityNegotiationV1"),
        QStringLiteral("alarmRecoveryAnchorV1")};
    QVERIFY(decode(object, &welcome));
    QVERIFY(welcome.negotiatedCapabilities.isEmpty());
    QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));

    // A project with no active revision remains a valid managed handshake.
    welcome.expectedConfigRevisions[QStringLiteral("project")].clear();
    QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));
}

void CapabilityNegotiationTests::negotiatedWelcomeKeepsIdentityAndCapacityChecks()
{
    auto hello = managedHello();
    hello.capabilities.insert(QStringLiteral("capabilityNegotiationV1"));
    auto welcome = welcomeFor(hello);
    welcome.negotiatedCapabilities = {QStringLiteral("capabilityNegotiationV1")};
    QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));

    auto candidate = welcome;
    candidate.nodeId = QStringLiteral("other-node");
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, candidate));
    candidate = welcome;
    candidate.instanceId = QStringLiteral("other-instance");
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, candidate));
    auto independentHello = hello;
    independentHello.mode = ForwardMode::Independent;
    QVERIFY(!ForwardHandshakeCodec::matchesHello(independentHello, welcome));
    candidate = welcome;
    candidate.sessionEpoch = 0;
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, candidate));
    candidate = welcome;
    candidate.expectedConfigRevisions.clear();
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, candidate));
    candidate = welcome;
    candidate.maxBatchBytes = 0;
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, candidate));
    candidate = welcome;
    candidate.maxBatchBytes = hello.maxBatchBytes + 1;
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, candidate));
    candidate = welcome;
    candidate.maxBatchBytes = 1;
    QVERIFY(ForwardHandshakeCodec::matchesHello(hello, candidate));
}

void CapabilityNegotiationTests::negotiatedWelcomeKeepsVersionAndAuthorityChecks_data()
{
    QTest::addColumn<QString>("field");
    QTest::addColumn<QJsonValue>("value");
    QTest::newRow("protocol-version") << QStringLiteral("protocolVersion")
                                      << QJsonValue(QStringLiteral("2"));
    QTest::newRow("schema-version") << QStringLiteral("schemaVersion")
                                    << QJsonValue(2);
    QTest::newRow("message-type") << QStringLiteral("messageType")
                                  << QJsonValue(QStringLiteral("ForwardHello"));
    QTest::newRow("management-authority") << QStringLiteral("managementAuthority")
                                          << QJsonValue(QStringLiteral("forward"));
}

void CapabilityNegotiationTests::negotiatedWelcomeKeepsVersionAndAuthorityChecks()
{
    QFETCH(QString, field);
    QFETCH(QJsonValue, value);

    auto hello = managedHello();
    hello.capabilities.insert(QStringLiteral("capabilityNegotiationV1"));
    auto object = welcomeObject(welcomeFor(hello));
    object.insert(QStringLiteral("negotiatedCapabilities"),
                  QJsonArray{QStringLiteral("capabilityNegotiationV1")});
    object.insert(field, value);
    ForwardWelcome welcome;
    QVERIFY(!decode(object, &welcome));
}

QTEST_GUILESS_MAIN(CapabilityNegotiationTests)
#include "capability_negotiation_tests.moc"
