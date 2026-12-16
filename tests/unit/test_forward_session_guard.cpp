#include "powercommscada/integration/forward/ForwardSessionGuard.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <limits>

using namespace powercommscada::integration::forward_;

namespace {

ForwardHello hello()
{
    ForwardHello result;
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.machineIdentityId = QStringLiteral("machine-1");
    result.mode = ForwardMode::Managed;
    result.appliedConfigRevision = QStringLiteral("revision-4");
    result.capabilities = {QStringLiteral("pointUpdateBatch"),
                           QStringLiteral("pointSnapshotCursor"),
                           QStringLiteral("eventBatch")};
    result.maxBatchBytes = 4096;
    result.supportedValueKinds = {QStringLiteral("doublePoint")};
    result.sourceProtocols = {QStringLiteral("modbusTcp")};
    return result;
}

RegisteredForwardNode registration()
{
    return {QStringLiteral("node-1"), QStringLiteral("machine-1"), true, true,
            {QStringLiteral("project-a"), QStringLiteral("project-b")}};
}

bool open(ForwardSessionGuard *guard, quint64 epoch = 7,
          std::optional<RegisteredForwardNode> registered = registration(),
          QHash<QString, QString> revisions =
              {{QStringLiteral("project-a"), QStringLiteral("revision-4")}})
{
    return guard->open(hello(), u"machine-1", registered,
                       {QStringLiteral("pointUpdateBatch")},
                       {QStringLiteral("doublePoint")},
                       {QStringLiteral("modbusTcp")}, revisions, epoch);
}

PointSnapshotCursor cursor()
{
    PointSnapshotCursor result;
    result.identity = {QStringLiteral("project-a"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), QStringLiteral("revision-4"),
                       QStringLiteral("stream-1")};
    result.snapshotId = QStringLiteral("snapshot-1");
    result.nextSequence = 42;
    return result;
}

PointUpdateBatch batch()
{
    PointUpdateBatch result;
    result.projectId = QStringLiteral("project-a");
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.configRevision = QStringLiteral("revision-4");
    result.streamId = QStringLiteral("stream-1");
    return result;
}

EventBatch eventBatch()
{
    EventBatch result;
    result.projectId = QStringLiteral("project-a");
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.configRevision = QStringLiteral("revision-4");
    result.streamId = QStringLiteral("event-stream-1");
    return result;
}

}  // namespace

class TestForwardSessionGuard : public QObject
{
    Q_OBJECT

private slots:
    void writesCrossRepositoryContractExample();
    void bindsGrantToTrustedScopeAndConfig();
    void rejectsUnknownOrStaleDataContext();
    void rejectsNodeActualRevisionDrift();
    void requiresDeclaredMessageCapability();
    void refusesInvalidAdmissionAndSessionEpoch();
    void encodesBoundedDeterministicWelcome();
    void optionalCapabilitiesDefaultToUnsupported();
    void optionalCapabilitiesUseTheHostAndPeerIntersection_data();
    void optionalCapabilitiesUseTheHostAndPeerIntersection();
    void requiredOptionalCapabilitiesMustBeNegotiated_data();
    void requiredOptionalCapabilitiesMustBeNegotiated();
    void reopeningDoesNotRetainOptionalSupport();
};

void TestForwardSessionGuard::writesCrossRepositoryContractExample()
{
    QFile file(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/forward-welcome.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    ForwardSessionGuard guard;
    QVERIFY(open(&guard));
    QByteArray encoded;
    QVERIFY(ForwardWelcomeCodec::encode(*guard.welcome(), &encoded));
    QCOMPARE(QJsonDocument::fromJson(encoded), QJsonDocument::fromJson(file.readAll()));
}

void TestForwardSessionGuard::bindsGrantToTrustedScopeAndConfig()
{
    ForwardSessionGuard guard;
    QVERIFY(!guard.welcome());
    QVERIFY(!guard.allowsSnapshotCursor(cursor()));
    QVERIFY(!guard.allowsPointBatch(batch(), 100));
    QVERIFY(!guard.allowsEventBatch(eventBatch(), 100));
    QVERIFY(open(&guard));
    const ForwardWelcome *grant = guard.welcome();
    QVERIFY(grant);
    QCOMPARE(grant->nodeId, QStringLiteral("node-1"));
    QCOMPARE(grant->sessionEpoch, quint64{7});
    QCOMPARE(grant->maxBatchBytes, 4096);
    QCOMPARE(grant->expectedConfigRevisions.size(), 2);
    QCOMPARE(grant->expectedConfigRevisions.value(QStringLiteral("project-a")),
             QStringLiteral("revision-4"));
    QVERIFY(grant->expectedConfigRevisions.value(QStringLiteral("project-b")).isEmpty());
    QVERIFY(guard.allowsSnapshotCursor(cursor()));
    QVERIFY(guard.allowsPointBatch(batch(), 4096));
    QVERIFY(guard.allowsEventBatch(eventBatch(), 4096));
    guard.clear();
    QVERIFY(!guard.welcome());
    QVERIFY(!guard.allowsPointBatch(batch(), 100));
    QVERIFY(!guard.allowsEventBatch(eventBatch(), 100));
}

void TestForwardSessionGuard::rejectsUnknownOrStaleDataContext()
{
    ForwardSessionGuard guard;
    QVERIFY(open(&guard));
    auto wrong = cursor();
    wrong.identity.projectId = QStringLiteral("project-b");
    QVERIFY(!guard.allowsSnapshotCursor(wrong));
    wrong = cursor();
    wrong.identity.projectId = QStringLiteral("outside-project");
    QVERIFY(!guard.allowsSnapshotCursor(wrong));
    wrong = cursor();
    wrong.identity.configRevision = QStringLiteral("old-revision");
    QVERIFY(!guard.allowsSnapshotCursor(wrong));
    wrong = cursor();
    wrong.identity.instanceId = QStringLiteral("instance-old");
    QVERIFY(!guard.allowsSnapshotCursor(wrong));

    auto pointBatch = batch();
    pointBatch.configRevision = QStringLiteral("old-revision");
    QVERIFY(!guard.allowsPointBatch(pointBatch, 100));
    pointBatch = batch();
    pointBatch.projectId = QStringLiteral("project-b");
    QVERIFY(!guard.allowsPointBatch(pointBatch, 100));
    pointBatch = batch();
    pointBatch.nodeId = QStringLiteral("node-2");
    QVERIFY(!guard.allowsPointBatch(pointBatch, 100));
    pointBatch = batch();
    QVERIFY(!guard.allowsPointBatch(pointBatch, 0));
    QVERIFY(!guard.allowsPointBatch(pointBatch, 4097));

    auto events = eventBatch();
    events.configRevision = QStringLiteral("old-revision");
    QVERIFY(!guard.allowsEventBatch(events, 100));
    events = eventBatch();
    events.projectId = QStringLiteral("project-b");
    QVERIFY(!guard.allowsEventBatch(events, 100));
    events = eventBatch();
    events.instanceId = QStringLiteral("instance-old");
    QVERIFY(!guard.allowsEventBatch(events, 100));
    events = eventBatch();
    QVERIFY(!guard.allowsEventBatch(events, 0));
    QVERIFY(!guard.allowsEventBatch(events, 4097));
}

void TestForwardSessionGuard::rejectsNodeActualRevisionDrift()
{
    ForwardSessionGuard guard;
    auto declaration = hello();
    declaration.appliedConfigRevision = QStringLiteral("old-revision");
    QVERIFY(guard.open(declaration, u"machine-1", registration(),
                       {QStringLiteral("pointUpdateBatch")},
                       {QStringLiteral("doublePoint")},
                       {QStringLiteral("modbusTcp")},
                       {{QStringLiteral("project-a"), QStringLiteral("revision-4")}}, 7));
    QVERIFY(guard.welcome());
    QVERIFY(!guard.allowsPointStream(cursor().identity));
    QVERIFY(!guard.allowsSnapshotCursor(cursor()));
    QVERIFY(!guard.allowsPointBatch(batch(), 100));
    QVERIFY(!guard.allowsEventBatch(eventBatch(), 100));
    guard.clear();
    QVERIFY(!guard.allowsPointStream(cursor().identity));
}

void TestForwardSessionGuard::requiresDeclaredMessageCapability()
{
    ForwardSessionGuard guard;
    auto declaration = hello();
    declaration.capabilities.remove(QStringLiteral("eventBatch"));
    QVERIFY(guard.open(declaration, u"machine-1", registration(),
                       {QStringLiteral("pointUpdateBatch")},
                       {QStringLiteral("doublePoint")},
                       {QStringLiteral("modbusTcp")},
                       {{QStringLiteral("project-a"),
                         QStringLiteral("revision-4")}}, 7));
    QVERIFY(guard.allowsPointBatch(batch(), 100));
    QVERIFY(!guard.allowsEventBatch(eventBatch(), 100));

    declaration = hello();
    declaration.capabilities.remove(QStringLiteral("pointUpdateBatch"));
    declaration.capabilities.remove(QStringLiteral("pointSnapshotCursor"));
    QVERIFY(guard.open(declaration, u"machine-1", registration(),
                       {QStringLiteral("eventBatch")},
                       {QStringLiteral("doublePoint")},
                       {QStringLiteral("modbusTcp")},
                       {{QStringLiteral("project-a"),
                         QStringLiteral("revision-4")}}, 8));
    QVERIFY(guard.allowsEventBatch(eventBatch(), 100));
    QVERIFY(!guard.allowsPointBatch(batch(), 100));
    QVERIFY(!guard.allowsSnapshotCursor(cursor()));
}

void TestForwardSessionGuard::refusesInvalidAdmissionAndSessionEpoch()
{
    ForwardSessionGuard guard;
    QVERIFY(open(&guard));
    QVERIFY(!open(&guard, 0));
    QVERIFY(!guard.welcome());
    QVERIFY(!open(&guard, 7, std::nullopt));
    auto disabled = registration();
    disabled.managed = false;
    QVERIFY(!open(&guard, 7, disabled));
    QVERIFY(!open(&guard, 7, registration(),
                  {{QStringLiteral("outside-project"),
                    QStringLiteral("revision-4")}}));
    QVERIFY(!open(&guard, 7, registration(),
                  {{QStringLiteral("project-a"),
                    QStringLiteral("bad revision")}}));
    QVERIFY(!guard.welcome());
}

void TestForwardSessionGuard::encodesBoundedDeterministicWelcome()
{
    ForwardSessionGuard guard;
    QVERIFY(open(&guard, std::numeric_limits<quint64>::max()));
    QByteArray encoded;
    QVERIFY(ForwardWelcomeCodec::encode(*guard.welcome(), &encoded));
    const QJsonObject object = QJsonDocument::fromJson(encoded).object();
    QCOMPARE(object.value(QStringLiteral("messageType")).toString(),
             QStringLiteral("ForwardWelcome"));
    QCOMPARE(object.value(QStringLiteral("managementAuthority")).toString(),
             QStringLiteral("scada"));
    QCOMPARE(object.value(QStringLiteral("sessionEpoch")).toString(),
             QStringLiteral("18446744073709551615"));
    const QJsonArray projects = object.value(QStringLiteral("projects")).toArray();
    QCOMPARE(projects.size(), 2);
    QCOMPARE(projects[0].toObject().value(QStringLiteral("projectId")).toString(),
             QStringLiteral("project-a"));
    QCOMPARE(projects[1].toObject().value(QStringLiteral("projectId")).toString(),
             QStringLiteral("project-b"));
    QVERIFY(projects[1].toObject().value(
        QStringLiteral("expectedConfigRevision")).isNull());

    ForwardWelcome invalid = *guard.welcome();
    invalid.sessionEpoch = 0;
    const QByteArray before = encoded;
    QVERIFY(!ForwardWelcomeCodec::encode(invalid, &encoded));
    QCOMPARE(encoded, before);
}

void TestForwardSessionGuard::optionalCapabilitiesDefaultToUnsupported()
{
    auto declaration = hello();
    declaration.capabilities.unite({"capabilityNegotiationV1", "iec61850ResourcesV1",
        "iec61850DataV1", "alarmRecoveryAnchorV1", "controlSimulationV1"});
    ForwardSessionGuard guard;
    QVERIFY(guard.open(declaration, u"machine-1", registration(), {}, {}, {},
        {{"project-a", "revision-4"}}, 7));
    QCOMPARE(guard.welcome()->negotiatedCapabilities,
        QSet<QString>{"capabilityNegotiationV1"});
}

void TestForwardSessionGuard::optionalCapabilitiesUseTheHostAndPeerIntersection_data()
{
    QTest::addColumn<QStringList>("declared");
    QTest::addColumn<QStringList>("supported");
    QTest::addColumn<QStringList>("expected");
    QTest::addColumn<bool>("admitted");
    QTest::newRow("managed-direct-without-feedback")
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1","controlManagedDirectV1"}
        << QStringList{"controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlManagedDirectV1"}
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1"} << true;
    QTest::newRow("managed-direct-ti45-without-typed-capability")
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlManagedDirectV1"}
        << QStringList{"controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlManagedDirectV1"}
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlManagedDirectV1"} << true;
    QTest::newRow("typed-control-without-feedback")
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1","controlTypedDeviceV2"}
        << QStringList{"controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlTypedDeviceV2"}
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1"} << true;
    QTest::newRow("typed-control-with-all-dependencies")
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlTypedDeviceV2"}
        << QStringList{"controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlTypedDeviceV2"}
        << QStringList{"capabilityNegotiationV1","controlContextV1","controlProtocolV1","controlProtocolFeedbackV1","controlTypedDeviceV2"} << true;
    QTest::newRow("ev8000-point-output")
        << QStringList{"capabilityNegotiationV1", "ev8000PointOutputV1"}
        << QStringList{"ev8000PointOutputV1"}
        << QStringList{"capabilityNegotiationV1", "ev8000PointOutputV1"} << true;
    QTest::newRow("network-requires-both-base-observers")
        << QStringList{"capabilityNegotiationV1","networkDiagnosticsV1"}
        << QStringList{"networkDiagnosticsV1"}
        << QStringList{"capabilityNegotiationV1"} << true;
    QTest::newRow("network-bases-negotiated")
        << QStringList{"capabilityNegotiationV1","channelStateV1","forwardingStateV1","networkDiagnosticsV1"}
        << QStringList{"channelStateV1","forwardingStateV1","networkDiagnosticsV1"}
        << QStringList{"capabilityNegotiationV1","channelStateV1","forwardingStateV1","networkDiagnosticsV1"} << true;
    QTest::newRow("explicit-derived-point-input")
        << QStringList{"capabilityNegotiationV1", "derivedPointInputV1"}
        << QStringList{"derivedPointInputV1"}
        << QStringList{"capabilityNegotiationV1", "derivedPointInputV1"} << true;
    QTest::newRow("host-does-not-enable-control")
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1", "controlSimulationV1"}
        << QStringList{"alarmRecoveryAnchorV1"}
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1"} << true;
    QTest::newRow("peer-does-not-declare-control")
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1"}
        << QStringList{"alarmRecoveryAnchorV1", "controlSimulationV1"}
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1"} << true;
    QTest::newRow("explicit-control-simulation")
        << QStringList{"capabilityNegotiationV1", "controlSimulationV1"}
        << QStringList{"controlSimulationV1"}
        << QStringList{"capabilityNegotiationV1", "controlSimulationV1"} << true;
    QTest::newRow("iec61850-data-without-resources")
        << QStringList{"capabilityNegotiationV1", "iec61850ResourcesV1", "iec61850DataV1"}
        << QStringList{"iec61850DataV1"}
        << QStringList{"capabilityNegotiationV1", "iec61850DataV1"} << true;
    QTest::newRow("both-iec61850-extensions")
        << QStringList{"capabilityNegotiationV1", "iec61850ResourcesV1", "iec61850DataV1"}
        << QStringList{"iec61850ResourcesV1", "iec61850DataV1"}
        << QStringList{"capabilityNegotiationV1", "iec61850ResourcesV1", "iec61850DataV1"} << true;
    QTest::newRow("unknown-peer-extension-is-not-reflected")
        << QStringList{"capabilityNegotiationV1", "futureCapabilityV2", "eventBatch"}
        << QStringList{"alarmRecoveryAnchorV1"}
        << QStringList{"capabilityNegotiationV1"} << true;
    QTest::newRow("unknown-host-extension-is-invalid")
        << QStringList{"capabilityNegotiationV1", "futureCapabilityV2"}
        << QStringList{"futureCapabilityV2"}
        << QStringList{} << false;
    QTest::newRow("base-capability-is-not-an-optional-host-setting")
        << QStringList{"capabilityNegotiationV1", "eventBatch"}
        << QStringList{"eventBatch"}
        << QStringList{} << false;
    QTest::newRow("legacy-peer-keeps-nine-field-welcome")
        << QStringList{"alarmRecoveryAnchorV1", "controlSimulationV1"}
        << QStringList{"alarmRecoveryAnchorV1", "controlSimulationV1"}
        << QStringList{} << true;
}

void TestForwardSessionGuard::optionalCapabilitiesUseTheHostAndPeerIntersection()
{
    QFETCH(QStringList, declared);
    QFETCH(QStringList, supported);
    QFETCH(QStringList, expected);
    QFETCH(bool, admitted);
    auto declaration = hello();
    declaration.capabilities.unite(QSet<QString>(declared.begin(), declared.end()));
    const QSet<QString> host(supported.begin(), supported.end());
    ForwardSessionGuard guard;
    QCOMPARE(guard.open(declaration, u"machine-1", registration(), {}, {}, {},
        {{"project-a", "revision-4"}}, 7, host), admitted);
    if (!admitted) { QVERIFY(!guard.welcome()); return; }
    QCOMPARE(guard.welcome()->negotiatedCapabilities,
        QSet<QString>(expected.begin(), expected.end()));
    QByteArray encoded;
    QVERIFY(ForwardWelcomeCodec::encode(*guard.welcome(), &encoded));
    const auto object = QJsonDocument::fromJson(encoded).object();
    QCOMPARE(object.size(), expected.isEmpty() ? 9 : 10);
    QCOMPARE(object.contains("negotiatedCapabilities"), !expected.isEmpty());
}

void TestForwardSessionGuard::requiredOptionalCapabilitiesMustBeNegotiated_data()
{
    QTest::addColumn<QString>("required");
    QTest::addColumn<bool>("declaresNegotiation");
    QTest::addColumn<bool>("declaresExtension");
    QTest::addColumn<bool>("hostSupportsExtension");
    QTest::addColumn<bool>("admitted");
    for (const auto &capability : {QStringLiteral("derivedPointInputV1"),QStringLiteral("iec61850ResourcesV1"),
        QStringLiteral("iec61850DataV1"), QStringLiteral("alarmRecoveryAnchorV1"),
        QStringLiteral("controlSimulationV1")}) {
        QTest::newRow(qPrintable(capability + "-host-unsupported"))
            << capability << true << true << false << false;
        QTest::newRow(qPrintable(capability + "-peer-unsupported"))
            << capability << true << false << true << false;
        QTest::newRow(qPrintable(capability + "-no-negotiation"))
            << capability << false << true << true << false;
        QTest::newRow(qPrintable(capability + "-both-supported"))
            << capability << true << true << true << true;
    }
}

void TestForwardSessionGuard::requiredOptionalCapabilitiesMustBeNegotiated()
{
    QFETCH(QString, required);
    QFETCH(bool, declaresNegotiation);
    QFETCH(bool, declaresExtension);
    QFETCH(bool, hostSupportsExtension);
    QFETCH(bool, admitted);
    auto declaration = hello();
    if (declaresNegotiation) declaration.capabilities.insert("capabilityNegotiationV1");
    if (declaresExtension) declaration.capabilities.insert(required);
    QSet<QString> host;
    if (hostSupportsExtension) host.insert(required);
    ForwardSessionGuard guard;
    QCOMPARE(guard.open(declaration, u"machine-1", registration(), {required}, {}, {},
        {{"project-a", "revision-4"}}, 7, host), admitted);
    QCOMPARE(guard.welcome() != nullptr, admitted);
    if (admitted) QVERIFY(guard.welcome()->negotiatedCapabilities.contains(required));
}

void TestForwardSessionGuard::reopeningDoesNotRetainOptionalSupport()
{
    auto declaration = hello();
    declaration.capabilities.unite({"capabilityNegotiationV1", "alarmRecoveryAnchorV1",
        "controlSimulationV1"});
    ForwardSessionGuard guard;
    QVERIFY(guard.open(declaration, u"machine-1", registration(), {}, {}, {},
        {{"project-a", "revision-4"}}, 7, {"alarmRecoveryAnchorV1", "controlSimulationV1"}));
    QVERIFY(guard.welcome()->negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    QVERIFY(guard.welcome()->negotiatedCapabilities.contains("controlSimulationV1"));
    guard.clear();
    QVERIFY(!guard.welcome());
    QVERIFY(guard.open(declaration, u"machine-1", registration(), {}, {}, {},
        {{"project-a", "revision-4"}}, 8));
    QCOMPARE(guard.welcome()->sessionEpoch, quint64{8});
    QCOMPARE(guard.welcome()->negotiatedCapabilities,
        QSet<QString>{"capabilityNegotiationV1"});
    QVERIFY(!guard.open(declaration, u"machine-1", registration(),
        {"alarmRecoveryAnchorV1"}, {}, {}, {{"project-a", "revision-4"}}, 9));
    QVERIFY(!guard.welcome());
}

QTEST_GUILESS_MAIN(TestForwardSessionGuard)
#include "test_forward_session_guard.moc"
