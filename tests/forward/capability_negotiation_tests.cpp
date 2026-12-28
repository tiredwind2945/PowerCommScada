#include "forwardhandshake.h"
#include "managedconfigservice.h"

#include <QCryptographicHash>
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

class PrepareTestEndpoint final : public PowerComm::App::IProtocolEndpoint
{
public:
    explicit PrepareTestEndpoint(PowerComm::App::ChannelId id) : m_id(std::move(id)) {}
    PowerComm::App::ChannelId channelId() const override { return m_id; }
    PowerComm::App::EndpointCapabilities capabilities() const override
    {
        return {true, true, true, true, 1, true};
    }
    PowerComm::App::AppStatus start() override
    {
        ++startCalls;
        return PowerComm::App::AppStatus::success();
    }
    PowerComm::App::AppStatus stop() override
    {
        return PowerComm::App::AppStatus::success();
    }
    PowerComm::App::AppStatus submit(const PowerComm::App::EndpointRequest &) override
    {
        return PowerComm::App::AppStatus::success();
    }
    void cancel(PowerComm::App::RequestId) override {}
    int startCalls = 0;

private:
    PowerComm::App::ChannelId m_id;
};

class PrepareTestFactory final : public PowerComm::App::EndpointFactory
{
public:
    PowerComm::App::AppResult<std::unique_ptr<PowerComm::App::IProtocolEndpoint>> create(
        const PowerComm::App::ChannelDefinition &channel,
        const QVector<PowerComm::App::PointBinding> &,
        const PowerComm::App::ResolvedProjectResources &) override
    {
        ++createCalls;
        auto endpoint = std::make_unique<PrepareTestEndpoint>(channel.id);
        lastEndpoint = endpoint.get();
        return PowerComm::App::AppResult<
            std::unique_ptr<PowerComm::App::IProtocolEndpoint>>::success(std::move(endpoint));
    }
    int createCalls = 0;
    PrepareTestEndpoint *lastEndpoint = nullptr;
};

PowerComm::App::ProjectModel prepareTestModel()
{
    PowerComm::App::ProjectModel model;
    PowerComm::App::ChannelDefinition channel;
    channel.id = {QStringLiteral("input")};
    channel.name = QStringLiteral("simulated input");
    channel.role = PowerComm::App::ChannelRole::Client;
    PowerComm::App::Iec104ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    channel.config = config;
    model.channels = {channel};
    return model;
}

QByteArray preparePayload(const QByteArray &model, const QSet<QString> &required)
{
    const QByteArray digest = QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex();
    return QJsonDocument(QJsonObject{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("PrepareConfig")},
        {QStringLiteral("projectId"), QStringLiteral("project")},
        {QStringLiteral("nodeId"), QStringLiteral("node")},
        {QStringLiteral("instanceId"), QStringLiteral("instance")},
        {QStringLiteral("sessionEpoch"), QStringLiteral("1")},
        {QStringLiteral("publicationId"), QStringLiteral("publication")},
        {QStringLiteral("configRevision"), QStringLiteral("next-revision")},
        {QStringLiteral("expectedActualRevision"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("initiatedBy"), QStringLiteral("user")},
        {QStringLiteral("changeScope"), QStringLiteral("fullNodeRuntime")},
        {QStringLiteral("requiredCapabilities"), capabilitiesArray(required)},
        {QStringLiteral("modelSchemaVersion"), 6},
        {QStringLiteral("modelBytes"), model.size()},
        {QStringLiteral("modelSha256"), QString::fromLatin1(digest)},
        {QStringLiteral("projectModelBase64"), QString::fromLatin1(model.toBase64())},
    }).toJson(QJsonDocument::Compact);
}

} // namespace

class CapabilityNegotiationTests final : public QObject
{
    Q_OBJECT

private slots:
    void restoredControlAndObservationCapabilitiesFitTheWireBudget()
    {
        auto hello = managedHello();
        hello.appliedConfigRevision = "restored";
        const QSet<QString> control{"controlContextV1","controlProtocolV1","controlProtocolFeedbackV1",
            "controlProtocolSceneV1","controlAutomaticProtocolV1","controlProtocolJournalQueryV1",
            "controlProtocolReleaseV1","controlSimulationV1","controlAutomaticSimulationV1"};
        const QSet<QString> recovery{"channelStateV1","pointUpdateBatch","pointSnapshotCursor","eventBatch",
            "capabilityNegotiationV1","recoveryObservationTransportV2","alarmRecoveryAnchorV1",
            "recoveryObservationsV1","recoveryObservationBoundariesV1","recoveryObservationsV2"};
        hello.capabilities.unite(control); hello.capabilities.unite(recovery);
        hello.capabilities.unite({"configReplace","configStateQuery","configEmptyStateV1","pointSnapshotSubsetV1",
            "pointDisplaySubsetV1","largeSingleModelV1","networkDiagnosticsV1","protocolEventsV1",
            "iec61850ResourcesV1","iec61850BundleV1","iec61850EngineeringV1","iec61850DataV1",
            "derivedPointInputV1","ev8000PointOutputV1","pointSnapshotCompactV2","runtimeBundleV1",
            "partitionedPointStreamV1","publicationQuiesceV1","forwardingStateV1"});
        QCOMPARE(hello.capabilities.size(),39);
        QByteArray payload;
        QVERIFY(!ForwardHandshakeCodec::encodeHello(hello,&payload));
        auto previous = hello;
        previous.capabilities.subtract({"derivedPointInputV1","controlProtocolReleaseV1","controlAutomaticProtocolV1"});
        auto expected = previous.capabilities;
        expected.subtract({"pointDisplaySubsetV1","largeSingleModelV1","networkDiagnosticsV1","protocolEventsV1"});
        ForwardHandshakeCodec::fitManagedCapabilityBudget(previous);
        QCOMPARE(previous.capabilities,expected);
        ForwardHandshakeCodec::fitManagedCapabilityBudget(hello);
        QCOMPARE(hello.capabilities.size(),ForwardHandshakeCodec::MaximumCapabilities);
        QVERIFY(hello.capabilities.contains(control) && hello.capabilities.contains(recovery));
        QVERIFY(hello.capabilities.contains("configReplace") && hello.capabilities.contains("configStateQuery"));
        QVERIFY(ForwardHandshakeCodec::encodeHello(hello,&payload));
        auto empty = managedHello();
        empty.capabilities.unite({"configEmptyStateV1","configReplace","configStateQuery"});
        const auto emptyOffer = empty.capabilities;
        ForwardHandshakeCodec::fitManagedCapabilityBudget(empty);
        QCOMPARE(empty.capabilities,emptyOffer);
    }
    void explicitNegotiationRequiresBothMarkers_data();
    void deferredAckPreviewNeedsBothPeersAndAnAppliedRecoveryOffer()
    {
        auto hello = managedHello();
        hello.appliedConfigRevision = "restored";
        const QSet<QString> base{"capabilityNegotiationV1","alarmRecoveryAnchorV1",
            "recoveryObservationBoundariesV1","recoveryObservationsV1",
            "recoveryObservationTransportV2","recoveryPointDisplayV1","recoveryPointPreviewV1"};
        hello.capabilities.unite(base);
        auto welcome = welcomeFor(hello);
        welcome.negotiatedCapabilities = base;
        welcome.negotiatedCapabilities.insert("pointAckPreviewV1");
        QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, welcome));
        hello.capabilities.insert("pointAckPreviewV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));
        for (const auto &required : base) {
            auto invalid = welcome;
            invalid.negotiatedCapabilities.remove(required);
            QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, invalid));
        }
        auto previous = welcome;
        previous.negotiatedCapabilities.remove("pointAckPreviewV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, previous));

        // The full auxiliary offer with protocol events and a configured node.
        hello.capabilities.unite({"configReplace","configStateQuery","configEmptyStateV1",
            "pointSnapshotSubsetV1","pointDisplaySubsetV1","largeSingleModelV1",
            "networkDiagnosticsV1","protocolEventsV1","iec61850ResourcesV1","iec61850BundleV1",
            "iec61850EngineeringV1","iec61850DataV1","derivedPointInputV1","ev8000PointOutputV1",
            "pointSnapshotCompactV2","runtimeBundleV1","partitionedPointStreamV1","publicationQuiesceV1",
            "forwardingStateV1","channelStateV1","pointUpdateBatch","pointSnapshotCursor","eventBatch",
            "iec104ControlInventoryV1","controlContextV1"});
        QCOMPARE(hello.capabilities.size(), 34);
        auto mono = hello;
        mono.capabilities.insert("recoveryObservationsV2");
        for (const auto required : {"configReplace", "configStateQuery"}) {
            auto limited = mono;
            limited.capabilities.remove(required);
            ForwardHandshakeCodec::fitManagedCapabilityBudget(limited);
            QVERIFY(!limited.capabilities.contains("pointAckPreviewV1"));
            QVERIFY(limited.capabilities.contains("configEmptyStateV1"));
            QVERIFY(limited.capabilities.contains("configFirstApply"));
        }
        auto control = mono;
        control.capabilities.insert("controlSimulationV1");
        auto original = control;
        original.capabilities.remove("pointAckPreviewV1");
        ForwardHandshakeCodec::fitManagedCapabilityBudget(original);
        ForwardHandshakeCodec::fitManagedCapabilityBudget(control);
        QCOMPARE(control.capabilities, original.capabilities);
        QVERIFY(!control.capabilities.contains("pointAckPreviewV1"));
        for (auto *offer : {&hello, &mono}) {
            ForwardHandshakeCodec::fitManagedCapabilityBudget(*offer);
            QCOMPARE(offer->capabilities.size(), ForwardHandshakeCodec::MaximumCapabilities);
            QVERIFY(offer->capabilities.contains("configReplace"));
            QVERIFY(offer->capabilities.contains("configStateQuery"));
            QVERIFY(!offer->capabilities.contains("configEmptyStateV1"));
            QVERIFY(offer->capabilities.contains("pointAckPreviewV1"));
            QVERIFY(ForwardHandshakeCodec::matchesHello(*offer, welcome));
            QByteArray payload;
            QVERIFY(ForwardHandshakeCodec::encodeHello(*offer, &payload));
        }
        QVERIFY(hello.capabilities.contains("configFirstApply"));
        QVERIFY(!mono.capabilities.contains("configFirstApply"));
    }

    void previewRequiresDisplayAndCanBeDroppedIndependently()
    {
        auto hello = managedHello();
        hello.appliedConfigRevision = "restored";
        const QSet<QString> display{"capabilityNegotiationV1", "alarmRecoveryAnchorV1",
            "recoveryObservationBoundariesV1", "recoveryObservationsV1",
            "recoveryObservationTransportV2", "recoveryPointDisplayV1"};
        hello.capabilities.unite(display);
        auto welcome = welcomeFor(hello);
        welcome.negotiatedCapabilities = display;
        welcome.negotiatedCapabilities.insert("recoveryPointPreviewV1");
        QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, welcome));
        hello.capabilities.insert("recoveryPointPreviewV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));
        for (const auto &required : display) {
            auto invalid = welcome;
            invalid.negotiatedCapabilities.remove(required);
            QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, invalid));
        }
        auto previous = welcome;
        previous.negotiatedCapabilities.remove("recoveryPointPreviewV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, previous));

        // Prefer both recovery capabilities over partial snapshot support,
        // then drop preview before dropping early display or its dependencies.
        hello.capabilities.insert("pointSnapshotSubsetV1");
        while (hello.capabilities.size() <= ForwardHandshakeCodec::MaximumCapabilities)
            hello.capabilities.insert(QStringLiteral("optional-%1").arg(hello.capabilities.size()));
        ForwardHandshakeCodec::fitManagedCapabilityBudget(hello);
        QVERIFY(!hello.capabilities.contains("pointSnapshotSubsetV1"));
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));
        hello.capabilities.insert("pointDependencyIsolationV1");
        ForwardHandshakeCodec::fitManagedCapabilityBudget(hello);
        QCOMPARE(hello.capabilities.size(), ForwardHandshakeCodec::MaximumCapabilities);
        QVERIFY(!hello.capabilities.contains("recoveryPointPreviewV1"));
        QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, welcome));
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, previous));
        QByteArray encoded;
        QVERIFY(ForwardHandshakeCodec::encodeHello(hello, &encoded));
    }

    void recoveryDisplayRequiresBoundariesAndFitsManagedOffer()
    {
        auto hello = managedHello();
        hello.appliedConfigRevision = "restored";
        const QSet<QString> dependencies{"recoveryObservationsV1", "recoveryObservationBoundariesV1",
                                         "alarmRecoveryAnchorV1", "recoveryObservationTransportV2"};
        hello.capabilities.unite(dependencies);
        hello.capabilities.unite({"capabilityNegotiationV1", "recoveryPointDisplayV1",
                                  "pointSnapshotSubsetV1", "pointDisplaySubsetV1"});
        while (hello.capabilities.size() <= ForwardHandshakeCodec::MaximumCapabilities)
            hello.capabilities.insert(QStringLiteral("optional-%1").arg(hello.capabilities.size()));
        auto expected = hello.capabilities;
        expected.remove("pointSnapshotSubsetV1");
        ForwardHandshakeCodec::fitManagedCapabilityBudget(hello);
        QCOMPARE(hello.capabilities, expected);
        auto welcome = welcomeFor(hello);
        welcome.negotiatedCapabilities = dependencies;
        welcome.negotiatedCapabilities.insert("capabilityNegotiationV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome)); // Previous SCADA.
        welcome.negotiatedCapabilities.insert("recoveryPointDisplayV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));
        for (const auto &required : dependencies) {
            auto invalid = welcome;
            invalid.negotiatedCapabilities.remove(required);
            QVERIFY(!ForwardHandshakeCodec::matchesHello(hello, invalid));
        }
        hello.capabilities.insert("pointDependencyIsolationV1");
        welcome.negotiatedCapabilities.insert("pointDependencyIsolationV1");
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));
        ForwardHandshakeCodec::fitManagedCapabilityBudget(hello);
        QCOMPARE(hello.capabilities.size(), ForwardHandshakeCodec::MaximumCapabilities);
        QVERIFY(!hello.capabilities.contains("recoveryPointDisplayV1"));
        QVERIFY(hello.capabilities.contains(dependencies));
    }
    void explicitNegotiationRequiresBothMarkers();
    void decodedCapabilitiesStillRequireBothMarkers_data();
    void decodedCapabilitiesStillRequireBothMarkers();
    void legacyWelcomeKeepsManagedHandshake_data();
    void legacyWelcomeKeepsManagedHandshake();
    void negotiatedWelcomeKeepsIdentityAndCapacityChecks();
    void rawTransportRequiresNewCapabilityOnBothPeers();
    void negotiatedWelcomeKeepsVersionAndAuthorityChecks_data();
    void negotiatedWelcomeKeepsVersionAndAuthorityChecks();
    void prepareRejectsAdvertisedButUnnegotiatedExtension_data();
    void prepareRejectsAdvertisedButUnnegotiatedExtension();
    void prepareKeepsLegacyBaseCapability();
    void networkDiagnosticsRequireBothBaseObservers(){
        auto hello=managedHello();hello.capabilities.unite({"capabilityNegotiationV1","channelStateV1","forwardingStateV1","networkDiagnosticsV1"});
        auto welcome=welcomeFor(hello);welcome.negotiatedCapabilities={"capabilityNegotiationV1","networkDiagnosticsV1"};QVERIFY(!ForwardHandshakeCodec::matchesHello(hello,welcome));
        welcome.negotiatedCapabilities.insert("channelStateV1");QVERIFY(!ForwardHandshakeCodec::matchesHello(hello,welcome));
        welcome.negotiatedCapabilities.insert("forwardingStateV1");QVERIFY(ForwardHandshakeCodec::matchesHello(hello,welcome));
    }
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
             QStringLiteral("controlSimulationV1"),QStringLiteral("networkDiagnosticsV1")}) {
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
    if (advertised.contains("networkDiagnosticsV1") || negotiated.contains("networkDiagnosticsV1")) {
        hello.capabilities.unite({"channelStateV1", "forwardingStateV1"});
        welcome.negotiatedCapabilities.unite({"channelStateV1", "forwardingStateV1"});
    }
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

void CapabilityNegotiationTests::rawTransportRequiresNewCapabilityOnBothPeers(){
    auto hello=managedHello();hello.capabilities.unite({"capabilityNegotiationV1","recoveryObservationsV1","recoveryObservationTransportV2"});
    auto welcome=welcomeFor(hello);welcome.negotiatedCapabilities={"capabilityNegotiationV1","recoveryObservationsV1"};
    QVERIFY(!ForwardHandshakeCodec::matchesHello(hello,welcome));
    welcome.negotiatedCapabilities.insert("recoveryObservationTransportV2");QVERIFY(ForwardHandshakeCodec::matchesHello(hello,welcome));
    hello.capabilities.remove("recoveryObservationTransportV2");QVERIFY(!ForwardHandshakeCodec::matchesHello(hello,welcome));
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

void CapabilityNegotiationTests::prepareRejectsAdvertisedButUnnegotiatedExtension_data()
{
    QTest::addColumn<QString>("extension");
    QTest::addColumn<bool>("welcomeHasMarker");
    for (const QString &extension : {
             QStringLiteral("iec61850ResourcesV1"),
             QStringLiteral("iec61850DataV1"),
             QStringLiteral("alarmRecoveryAnchorV1"),
             QStringLiteral("controlSimulationV1"), QStringLiteral("networkDiagnosticsV1")}) {
        const QByteArray name = extension.toUtf8();
        QTest::newRow((name + "-legacy-welcome").constData()) << extension << false;
        QTest::newRow((name + "-marker-only-welcome").constData()) << extension << true;
    }
}

void CapabilityNegotiationTests::prepareRejectsAdvertisedButUnnegotiatedExtension()
{
    QFETCH(QString, extension);
    QFETCH(bool, welcomeHasMarker);

    auto hello = managedHello();
    hello.capabilities.unite({QStringLiteral("capabilityNegotiationV1"), extension});
    auto welcome = welcomeFor(hello);
    welcome.expectedConfigRevisions[QStringLiteral("project")].clear();
    if (welcomeHasMarker)
        welcome.negotiatedCapabilities.insert(QStringLiteral("capabilityNegotiationV1"));
    QVERIFY(ForwardHandshakeCodec::matchesHello(hello, welcome));

    const auto encoded = PowerComm::App::ProjectModelJsonCodec::encode(prepareTestModel());
    QVERIFY(encoded);
    const QByteArray payload = preparePayload(encoded.value(),
        {QStringLiteral("configFirstApply"), extension});
    PrepareConfig request;
    QVERIFY(ConfigPublicationCodec::decodePrepare(payload, &request));
    QVERIFY(ConfigPublicationCodec::matchesWelcome(request.context, welcome));

    ManagedConfigService service;
    auto factory = std::make_shared<PrepareTestFactory>();
    QByteArray result;
    QVERIFY(service.prepare(payload, welcome, &result, factory, hello.capabilities));
    const QJsonObject response = QJsonDocument::fromJson(result).object();
    QCOMPARE(response.value(QStringLiteral("phase")), QJsonValue(QStringLiteral("rejected")));
    QCOMPARE(response.value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("UNSUPPORTED_OPERATION")));
    QVERIFY(response.value(QStringLiteral("actualRevision")).isNull());
    QCOMPARE(factory->createCalls, 0);
    QCOMPARE(service.runtime().state(), PowerComm::App::ProjectRuntimeState::Empty);
    QVERIFY(service.runtime().project().channels.isEmpty());
    QVERIFY(service.actualRevision().isEmpty());
    QVERIFY(service.activeProjectId().isEmpty());
    QVERIFY(!service.isApplying());
}

void CapabilityNegotiationTests::prepareKeepsLegacyBaseCapability()
{
    const auto hello = managedHello();
    auto welcome = welcomeFor(hello);
    welcome.expectedConfigRevisions[QStringLiteral("project")].clear();
    QVERIFY(welcome.negotiatedCapabilities.isEmpty());
    const auto encoded = PowerComm::App::ProjectModelJsonCodec::encode(prepareTestModel());
    QVERIFY(encoded);
    const QByteArray payload = preparePayload(encoded.value(),
        {QStringLiteral("configFirstApply")});

    ManagedConfigService service;
    auto factory = std::make_shared<PrepareTestFactory>();
    QByteArray result;
    QVERIFY(service.prepare(payload, welcome, &result, factory, hello.capabilities));
    const QJsonObject response = QJsonDocument::fromJson(result).object();
    QCOMPARE(response.value(QStringLiteral("phase")), QJsonValue(QStringLiteral("prepared")));
    QVERIFY(response.value(QStringLiteral("errorCode")).isNull());
    QVERIFY(response.value(QStringLiteral("actualRevision")).isNull());
    QCOMPARE(factory->createCalls, 0);
    QVERIFY(!factory->lastEndpoint);
    QCOMPARE(service.runtime().state(), PowerComm::App::ProjectRuntimeState::Ready);
    QVERIFY(service.actualRevision().isEmpty());
    QVERIFY(service.activeProjectId().isEmpty());
    QVERIFY(!service.isApplying());
}

QTEST_GUILESS_MAIN(CapabilityNegotiationTests)
#include "capability_negotiation_tests.moc"
