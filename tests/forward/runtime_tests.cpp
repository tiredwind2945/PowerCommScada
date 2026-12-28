#include <powercomm/forwardwire/ChannelState.h>
#include <powercomm/forwardwire/ProtocolEvents.h>
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <powercomm/forwardwire/DerivedPoint.h>
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>
#include <powercomm/forwardwire/PartitionDataFrame.h>
#include <powercommscada/integration/forward/RuntimeModelBuilder.h>
#include <powercommscada/integration/forward/ConfigPublication.h>
#include <powercommscada/integration/forward/PointStreamReceiver.h>
#include <QUdpSocket>
#include <QNetworkDatagram>
#include "forwardruntimehost.h"
#include "forwardhandshake.h"
#include "configpublication.h"
#include "pointobservationprojector.h"
#include "soeeventbatchencoder.h"
#include "pointsnapshotencoder.h"
#include "pointstreamjournal.h"
#include "soeeventcollector.h"
#include "managedconfigservice.h"
#include "managedobservationsender.h"
#include "managedscadatlsclient.h"
#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/controlwire/ProtocolRecovery.h>
#include <powercomm/iec104/iec104server.h>
#include <powercomm/iec104/iec104client.h>
#include <powercomm/common/pointtype.h>
#include "managedpointsource.h"
#include "application/runtimemetrics.h"
#include "application/iec104configuration.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTimeZone>
#include <QTcpServer>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QtTest>
#ifdef Q_OS_LINUX
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>
#include <qscopeguard.h>
#endif
#include <QtEndian>

#include <limits>
#include <algorithm>
#include <atomic>
#include <thread>

using namespace PowerComm::App;
using PowerCommForwarder::ForwardRuntimeHost;
namespace Scada = PowerCommForwarder::Scada;

namespace {
std::atomic_int inputOverflowDiagnosticCount{0};
void captureInputOverflowDiagnostic(QtMsgType, const QMessageLogContext &, const QString &message)
{
    if(message.startsWith(QStringLiteral("FORWARD_INPUT_RETRY_CAPACITY_EXHAUSTED")))
        ++inputOverflowDiagnosticCount;
}
class SimulatedEndpoint final : public IProtocolEndpoint
{
public:
    explicit SimulatedEndpoint(ChannelId id, bool ready, std::optional<ChannelState> initial = {})
        : m_id(std::move(id)), m_ready(ready), m_initial(initial) {}
    ChannelId channelId() const override { return m_id; }
    EndpointCapabilities capabilities() const override { return {true, true, true, true, 1, true}; }
    AppStatus start() override {
        if (m_initial) publishState(*m_initial);
        else if (m_ready) publishState(ChannelState::Running);
        return AppStatus::success();
    }
    void setChannelState(ChannelState state) { publishState(state); }
    AppStatus stop() override { publishState(ChannelState::Stopped); return AppStatus::success(); }
    AppStatus submit(const EndpointRequest &) override { return AppStatus::success(); }
    void cancel(RequestId) override {}
private:
    ChannelId m_id;
    bool m_ready;
    std::optional<ChannelState> m_initial;
};

class SimulatedFactory final : public EndpointFactory
{
public:
    bool ready = true;
    QHash<QString, SimulatedEndpoint *> endpoints;
    QHash<QString, ChannelState> initialStates;
    AppResult<std::unique_ptr<IProtocolEndpoint>> create(
        const ChannelDefinition &channel, const QVector<PointBinding> &,
        const ResolvedProjectResources &) override
    {
        const auto initial=initialStates.constFind(channel.id.value);
        auto endpoint = std::make_unique<SimulatedEndpoint>(channel.id, ready,
            initial==initialStates.cend()?std::optional<ChannelState>{}:std::optional<ChannelState>{initial.value()});
        endpoints.insert(channel.id.value, endpoint.get());
        return AppResult<std::unique_ptr<IProtocolEndpoint>>::success(std::move(endpoint));
    }
};

ProjectModel project()
{
    ProjectModel model;
    ChannelDefinition channel;
    channel.id = {QStringLiteral("input")};
    channel.name = QStringLiteral("simulated input");
    channel.role = ChannelRole::Client;
    Iec104ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    channel.config = config;
    model.channels = {channel};
    return model;
}

PointBinding streamBinding(int number)
{
    PointBinding binding;
    binding.id = {QStringLiteral("binding-%1").arg(number)};
    binding.pointId = {QStringLiteral("point-%1").arg(number)};
    binding.channelId = {QStringLiteral("channel-1")};
    binding.address = Iec104Address{quint32(number), 1};
    return binding;
}

ProjectModel projectWithDerivedOutput()
{
    auto model = project();
    auto input = streamBinding(1);
    input.channelId = {QStringLiteral("input")};
    PointDefinition original;
    original.id = input.pointId;
    original.name = QStringLiteral("original logical point");
    original.kind = PointKind::Status;
    original.valueType = ValueType::Boolean;
    auto derived = original;
    derived.id = {QStringLiteral("forward-derived")};
    derived.name = QStringLiteral("runtime-only output");
    model.points = {original, derived};
    ChannelDefinition output;
    output.id = {QStringLiteral("output")};
    output.name = QStringLiteral("local UDP output");
    output.protocol = ProtocolKind::Udp;
    output.role = ChannelRole::Sender;
    UdpSenderConfig udp;
    udp.remoteAddress = QStringLiteral("127.0.0.1");
    udp.remotePort = 19001;
    output.config = udp;
    model.channels.append(output);
    PointBinding outgoing;
    outgoing.id = {QStringLiteral("output-binding")};
    outgoing.pointId = derived.id;
    outgoing.channelId = output.id;
    outgoing.mode = BindingMode::DataOutput;
    outgoing.address = UdpPointAddress{QStringLiteral("position")};
    model.bindings = {input, outgoing};
    MappingGroupDefinition group;
    group.id = {QStringLiteral("inversion")};
    group.name = QStringLiteral("inversion");
    model.mappingGroups = {group};
    MappingRule mapping;
    mapping.id = {QStringLiteral("invert")};
    mapping.sourcePointId = original.id;
    mapping.targetPointId = derived.id;
    mapping.operation = MappingOperation::BoolInvert;
    mapping.groupId = group.id;
    model.mappings = {mapping};
    ForwardRule route;
    route.id = {QStringLiteral("route")};
    route.sourceChannelId = input.channelId;
    route.targetChannelId = output.id;
    route.mappingGroupId = group.id;
    route.sendPolicy.mode = ForwardSendMode::EveryUpdate;
    model.forwardRules = {route};
    return model;
}

PointStoreEvent streamEvent(const PointBinding &binding, quint64 storeSequence,
                            quint64 generation, bool value)
{
    PointStoreEvent event;
    event.sequence = storeSequence;
    event.current.pointId = binding.pointId;
    event.current.value = value;
    event.current.quality.validity = Validity::Good;
    event.current.quality.protocolRawCode = QByteArray(1, char(0));
    event.current.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
    event.propagation.originBindingId = binding.id;
    event.propagation.originChannelId = binding.channelId;
    event.propagation.originGeneration = generation;
    return event;
}

QByteArray encodedProject()
{
    const auto encoded = ProjectModelJsonCodec::encode(project());
    return encoded ? encoded.value() : QByteArray{};
}

Scada::ForwardHello handshakeHello()
{
    Scada::ForwardHello hello;
    hello.nodeId = QStringLiteral("node-1");
    hello.instanceId = QStringLiteral("instance-1");
    hello.machineIdentityId = QStringLiteral("machine-1");
    hello.mode = Scada::ForwardMode::Managed;
    hello.appliedConfigRevision = QStringLiteral("revision-3");
    hello.capabilities = {QStringLiteral("pointUpdateBatch"),
                          QStringLiteral("pointSnapshotCursor")};
    hello.maxBatchBytes = 4096;
    hello.supportedValueKinds = {QStringLiteral("int64"),
                                 QStringLiteral("doublePoint")};
    hello.sourceProtocols = {QStringLiteral("modbusTcp"),
                             QStringLiteral("iec104")};
    return hello;
}

QByteArray encodedWelcome()
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ForwardWelcome")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("managementAuthority"), QStringLiteral("scada")},
        {QStringLiteral("sessionEpoch"), QStringLiteral("7")},
        {QStringLiteral("maxBatchBytes"), 4096},
        {QStringLiteral("projects"), QJsonArray{
            QJsonObject{{QStringLiteral("projectId"), QStringLiteral("project-a")},
                        {QStringLiteral("expectedConfigRevision"), QJsonValue(QJsonValue::Null)}},
            QJsonObject{{QStringLiteral("projectId"), QStringLiteral("project-b")},
                        {QStringLiteral("expectedConfigRevision"), QJsonValue(QJsonValue::Null)}}}},
    }).toJson(QJsonDocument::Compact);
}

Scada::ForwardWelcome configWelcome()
{
    Scada::ForwardWelcome welcome;
    welcome.nodeId = QStringLiteral("node-1");
    welcome.instanceId = QStringLiteral("instance-1");
    welcome.sessionEpoch = 7;
    welcome.maxBatchBytes = 4096;
    welcome.expectedConfigRevisions.insert(QStringLiteral("project-a"),
                                            QString{});
    return welcome;
}

QByteArray preparePayload(QByteArray model = encodedProject())
{
    const QByteArray digest = QCryptographicHash::hash(
        model, QCryptographicHash::Sha256).toHex();
    return QJsonDocument(QJsonObject{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("PrepareConfig")},
        {QStringLiteral("projectId"), QStringLiteral("project-a")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("sessionEpoch"), QStringLiteral("7")},
        {QStringLiteral("publicationId"), QStringLiteral("publication-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-4")},
        {QStringLiteral("expectedActualRevision"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("initiatedBy"), QStringLiteral("user-1")},
        {QStringLiteral("changeScope"), QStringLiteral("fullNodeRuntime")},
        {QStringLiteral("requiredCapabilities"), QJsonArray{}},
        {QStringLiteral("modelSchemaVersion"), 6},
        {QStringLiteral("modelBytes"), model.size()},
        {QStringLiteral("modelSha256"), QString::fromLatin1(digest)},
        {QStringLiteral("projectModelBase64"), QString::fromLatin1(model.toBase64())},
    }).toJson(QJsonDocument::Compact);
}

QByteArray activatePayload(const QByteArray &prepare)
{
    QJsonObject object = QJsonDocument::fromJson(prepare).object();
    object.remove(QStringLiteral("expectedActualRevision"));
    object.remove(QStringLiteral("initiatedBy"));
    object.remove(QStringLiteral("changeScope"));
    object.remove(QStringLiteral("requiredCapabilities"));
    object.remove(QStringLiteral("modelSchemaVersion"));
    object.remove(QStringLiteral("modelBytes"));
    object.remove(QStringLiteral("projectModelBase64"));
    object.insert(QStringLiteral("messageType"), QStringLiteral("ActivateConfig"));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool makeTestCertificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {
        QStringLiteral("req"), QStringLiteral("-x509"),
        QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
        QStringLiteral("-nodes"), QStringLiteral("-days"), QStringLiteral("1"),
        QStringLiteral("-keyout"), name + QStringLiteral(".key"),
        QStringLiteral("-out"), name + QStringLiteral(".crt"),
        QStringLiteral("-subj"), QStringLiteral("/CN=") + name,
        QStringLiteral("-addext"), QStringLiteral("subjectAltName=DNS:localhost"),
    });
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate testCertificate(const QString &directory, const QString &name)
{
    const auto certificates = QSslCertificate::fromPath(
        directory + u"/" + name + u".crt", QSsl::Pem);
    return certificates.isEmpty() ? QSslCertificate{} : certificates.first();
}

QSslKey testKey(const QString &directory, const QString &name)
{
    QFile file(directory + u"/" + name + u".key");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem);
}

QSslConfiguration testTlsConfiguration(const QString &directory,
                                       const QString &name,
                                       const QString &trusted)
{
    auto config = QSslConfiguration::defaultConfiguration();
    config.setProtocol(QSsl::TlsV1_3OrLater);
    config.setLocalCertificate(testCertificate(directory, name));
    config.setPrivateKey(testKey(directory, name));
    config.setCaCertificates({testCertificate(directory, trusted)});
    config.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return config;
}

QByteArray tlsFrame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray takeTlsFrame(QSslSocket *socket, QByteArray *buffer)
{
    for (int i = 0; i < 500; ++i) {
        *buffer += socket->readAll();
        if (buffer->size() >= 4) {
            const quint32 count = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer->constData()));
            if (buffer->size() >= qsizetype(count) + 4) {
                const QByteArray payload = buffer->mid(4, count);
                buffer->remove(0, count + 4);
                return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}
}

class RuntimeTests : public QObject
{
    Q_OBJECT
private slots:
    void restrictedModelVersionIsBoundToPrepareAndSnapshot();
    void metricsUseMonotonicWindowsAndPreserveRestartCounters();
    void metricsResetAndDetectAggregateOverflow();
    void collectorCapturesOnlySourceSoeAndRejectsBindingMismatch();
    void rejectsMalformedAndUnsupportedModels();
    void derivedInputReachesRealUdpAndExpiredLeaseNeverReopens();
    void startsAndStopsSimulatedRuntime();
    void commandLineValidatesWithoutStarting();
    void processRunsAndStopsOnTerminate();
    void handshakeMatchesScadaContractExamples();
    void handshakeRejectsMalformedWelcome();
    void prepareDoesNotChangeRuntimeAndActivateReportsActual();
    void configRejectsInvalidDigestAndStaleSession();
    void configRequiresNegotiatedProtocolExtensions();
    void patrolOutputRequiresNegotiatedCapability();
    void configStateProofRequiresScopedQueryAndCommittedRuntime();
    void managedTlsRecoverySessionOnlyAnswersStateQueries();
    void managedTlsQuiesceAllowsReplacementWithoutOldValues_data();
    void managedTlsQuiesceAllowsReplacementWithoutOldValues();
    void observationMonoKeepsProducerAliveDuringRealChannelDisconnect();
    void observationUpgradeSendsDistinctCapturesAndBindsAnchorOverTls_data();
    void observationUpgradeSendsDistinctCapturesAndBindsAnchorOverTls();
    void invalidatedV2BacklogDoesNotBreakFreshTlsPointStream();
    void optionalObservationCaptureStopsWhileSoeContinues();
    void managedProtocolEventsPersistOfflineAndAcknowledgeExactBatch();
    void managedChannelStateObservesRealIec104AndHonorsNegotiation_data();
    void managedChannelStateObservesRealIec104AndHonorsNegotiation();
    void activationTimeoutDoesNotClaimApplied();
    void disconnectedInputCanActivateAndRestoreWithoutAcceptingFailedOutput();
    void offlineIec104InputRetriesPastStartupDeadline();
    void nonRetryingOrInitializingInputStillTimesOut();
    void replacementFailureRestoresCommittedSnapshot();
    void configMatchesScadaWireExamples();
    void largeSinglePrepareCrossesFormerFrameLimit();
    void appliedSnapshotRestoresOnlyAfterRuntimeRunning();
    void corruptOrUnwritableSnapshotNeverReportsApplied();
    void processRestoresAppliedManagedSnapshot();
    void managedTlsClientAppliesOnlyThroughAuthenticatedSession();
    void managedTlsClientStagesBundleBeforeActivation();
    void managedIec104ControlInventoryLoadsOnlyAfterCommit_data();
    void managedIec104ControlInventoryLoadsOnlyAfterCommit();
    void managedTlsClientRejectsUntrustedWelcome();
    void managedProcessFirstActivationThroughTls();
    void emptyManagedProcessIsReadyBeforeCenterBusinessSelection();
    void projectsTypedIec104ObservationWithoutLosingOriginOrTime();
    void projectsCountersWithBcrWithoutQdsCoercion();
    void projectsIec104SoeWithoutInventingNativeIdentity();
    void encodesBoundedSoeEventBatchWithStableOrder();
    void rejectsAmbiguousIec104Observation();
    void encodesBoundedPointSnapshotWithDigest();
    void compactPointSnapshotEncodesMoreThan4096();
    void extendedJournalRetainsMoreThan4096Updates();
    void compactPointSnapshotEndToEnd();
    void dependencyCoverageFirstValueAndRecoveryEndToEnd();
    void subsetPointSnapshotEndToEnd_data();
    void subsetPointSnapshotEndToEnd();
    void managedPointStreamDoesNotWaitForMissingFirstValues_data();
    void managedPointStreamDoesNotWaitForMissingFirstValues();
    void rejectsIncompletePointSnapshot();
    void maximumPointSnapshotFitsAdvertisedBudget();
    void managedPointStreamRecoversAfterSmallPeerBudget();
    void journalsContiguousUpdatesAfterFrozenSnapshot();
    void handoffPreviewRetainsJournalAndHonorsCapacity();
    void journalOverflowAndStoreGapRequireNewStream();
    void journalRejectsGenerationRegressionAndSoe();
    void managedPointSourceKeepsPreSessionProvenance();
    void managedPointSourceConsumesOwnerBurstsAndRejectsOldQueuedNotifications();
    void managedPointSourceStreamsInputsWhileDerivedEventsAdvanceStoreCursor();
    void managedPointSourceDoesNotSilentlySkipUnsupportedEnabledInputs();
    void protocolControlCliGuards();
    void observationRetentionCliGuards();
    void managedProtocolControl_data();
    void managedProtocolControl();
    void managedTlsPointSnapshotAndIncrementRespectAckBoundary_data();
    void managedTlsPointSnapshotAndIncrementRespectAckBoundary();
    void recoveryDisplayDuringRawReplay_data();
    void recoveryDisplayDuringRawReplay();
    void managedTlsCompactSnapshotSingleSource5000();
    void managedTlsAlarmAnchorFencesSnapshotAndRequiresExactReceipt_data();
    void managedTlsAlarmAnchorFencesSnapshotAndRequiresExactReceipt();
    void managedCaptureKeepsPendingOutputsButRejectsUnmatchedInput();
    void managedPendingOutputDiagnosticsScale();
    void inputOverflowDiagnosticIsBounded();
};
void RuntimeTests::restrictedModelVersionIsBoundToPrepareAndSnapshot()
{
    const QByteArray model=QByteArrayLiteral("{\"schemaVersion\":7}");
    auto payload=QJsonDocument::fromJson(preparePayload(model)).object();Scada::PrepareConfig request;
    QVERIFY(!Scada::ConfigPublicationCodec::decodePrepare(QJsonDocument(payload).toJson(QJsonDocument::Compact),&request));
    payload["modelSchemaVersion"]=7;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(QJsonDocument(payload).toJson(QJsonDocument::Compact),&request));
    QTemporaryDir dir;QVERIFY(dir.isValid());Scada::ManagedConfigSnapshotStore store(dir.filePath("snapshot.json"));
    QVERIFY(store.save(request));Scada::ManagedConfigSnapshot snapshot;QVERIFY(store.load(&snapshot));QCOMPARE(snapshot.projectModelJson,model);
}

void RuntimeTests::inputOverflowDiagnosticIsBounded()
{
    const auto originalBatch=qgetenv("POWERCOMM_IEC104_BATCH_INPUT");
    const bool hadBatch=qEnvironmentVariableIsSet("POWERCOMM_IEC104_BATCH_INPUT");
    qputenv("POWERCOMM_IEC104_BATCH_INPUT","0");
    const auto restoreBatch=qScopeGuard([&]{if(hadBatch)qputenv("POWERCOMM_IEC104_BATCH_INPUT",originalBatch);else qunsetenv("POWERCOMM_IEC104_BATCH_INPUT");});
    Scada::ManagedConfigService service;
    auto model=project();PointDefinition point;point.id={"point-1"};point.name="input";model.points={point};
    auto binding=streamBinding(1);binding.channelId=model.channels.first().id;model.bindings={binding};
    auto factory=std::make_shared<SimulatedFactory>();
    QVERIFY(service.runtime().load(model,{},factory));QVERIFY(service.runtime().start());
    QTRY_COMPARE(service.runtime().state(),ProjectRuntimeState::Running);
    QObject receiver;QVERIFY(service.runtime().pointStore()->subscribeAll(&receiver,[](PointStoreEventKind,const PointStoreEvent &){}));
    auto *input=factory->endpoints.value(binding.channelId.value);QVERIFY(input);
    EndpointDataEvent event;event.channelId=binding.channelId;event.generation=input->generation();event.address=binding.address;
    event.value=true;event.quality.validity=Validity::Good;event.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();
    for(int i=0;i<PointRuntimeStore::MaximumPendingSubscriptionEvents;++i)input->dataReceived(event);
    QCoreApplication::sendPostedEvents(service.runtime().channelManager(),QEvent::MetaCall);
    inputOverflowDiagnosticCount=0;const auto oldHandler=qInstallMessageHandler(captureInputOverflowDiagnostic);
    const auto restoreHandler=qScopeGuard([&]{qInstallMessageHandler(oldHandler);});
    event.quality.protocolRawCode=QByteArray(1024*1024,'x');
    for(int i=0;i<130;++i)input->dataReceived(event);
    QCoreApplication::sendPostedEvents(service.runtime().channelManager(),QEvent::MetaCall);
    QCOMPARE(service.runtime().inputDeliveryStatistics().overflows,quint64(1));
    QCOMPARE(inputOverflowDiagnosticCount.load(),1);
    service.runtime().runtimeError({AppErrorCode::QueueFull,QStringLiteral("duplicate diagnostic"),{}, {}});
    QCOMPARE(inputOverflowDiagnosticCount.load(),1);
    QTRY_COMPARE(service.runtime().state(),ProjectRuntimeState::Stopped);
}

void RuntimeTests::managedTlsQuiesceAllowsReplacementWithoutOldValues_data()
{
    QTest::addColumn<bool>("wrongPublication");
    QTest::newRow("replace") << false;
    QTest::newRow("different-task-rejected") << true;
}

void RuntimeTests::managedTlsQuiesceAllowsReplacementWithoutOldValues()
{
    QFETCH(bool, wrongPublication);
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty()) QSKIP("TLS/OpenSSL unavailable");
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), "localhost")); QVERIFY(makeTestCertificate(directory.path(), "client"));
    auto model = project(); auto binding = streamBinding(1); binding.channelId = {"input"};
    PointDefinition point; point.id = binding.pointId; point.name = "offline-input";
    point.kind = PointKind::Status; point.valueType = ValueType::Boolean;
    model.points = {point}; model.bindings = {binding};
    const auto encoded = ProjectModelJsonCodec::encode(model); QVERIFY(encoded);
    Scada::PrepareConfig old;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()), &old));
    const auto path = directory.filePath("applied.json"); QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(old));
    auto factory = std::make_shared<SimulatedFactory>();
    PowerCommForwarder::DurableEventQueue events; QSignalSpy eventReady(&events, &PowerCommForwarder::DurableEventQueue::ready);
    QVERIFY(events.open(directory.filePath("events.db"))); QTRY_COMPARE(eventReady.size(), 1); QVERIFY(eventReady[0][0].toBool());
    PowerCommForwarder::DurableObservationQueue observations;
    QSignalSpy observationReady(&observations, &PowerCommForwarder::DurableObservationQueue::ready);
    QSignalSpy pages(&observations, &PowerCommForwarder::DurableObservationQueue::pageReady);
    observations.open(directory.filePath("observations.db")); QTRY_COMPARE(observationReady.size(), 1); QVERIFY(observationReady[0][0].toBool());
    Scada::ManagedConfigService service(5000, path);
    service.setEventQueue(&events); service.setObservationQueue(&observations);
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    QVERIFY(service.restore(u"node-1", factory)); QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, 5000);
    QVERIFY(restored[0][0].toBool()); QCOMPARE(service.actualRevision(), QString("revision-4"));
    QTRY_VERIFY(observations.status()["captureActive"].toBool());
    const auto oldStream = observations.status()["streamId"].toString(); QVERIFY(!oldStream.isEmpty());
    QCOMPARE(service.pointSource()->bindings().size(), 1); QVERIFY(service.pointSource()->latest().isEmpty());
    QSslServer server; server.setSslConfiguration(testTlsConfiguration(directory.path(), "localhost", "client"));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0)); QPointer<QSslSocket> socket;
    connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] { socket = qobject_cast<QSslSocket *>(server.nextPendingConnection()); });
    auto hello = handshakeHello(); hello.appliedConfigRevision = "revision-4";
    hello.capabilities = {"capabilityNegotiationV1", "publicationQuiesceV1", "configReplace"};
    Scada::ManagedScadaTlsClient client; QSignalSpy disconnected(&client, &Scada::ManagedScadaTlsClient::disconnected);
    QVERIFY(client.connectToScada("127.0.0.1", server.serverPort(), "localhost", testTlsConfiguration(directory.path(), "client", "localhost"), hello, &service, factory));
    QTRY_VERIFY_WITH_TIMEOUT(socket, 5000); QByteArray buffer; QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    auto welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    welcome["projects"] = QJsonArray{QJsonObject{{"projectId", "project-a"}, {"expectedConfigRevision", "revision-4"}}};
    welcome["negotiatedCapabilities"] = QJsonArray{"capabilityNegotiationV1", "publicationQuiesceV1"};
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact))); QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 5000);
    // This Welcome did not negotiate recovery observations. It seals the old
    // stream before quiescing; replacement must not reopen or rewrite it.
    QTRY_VERIFY(!observations.status()["captureActive"].toBool());
    QJsonObject stop{{"protocolVersion", "1"}, {"schemaVersion", 1}, {"messageType", "PublicationQuiesce"},
        {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"}, {"sessionEpoch", "7"},
        {"configRevision", "revision-4"}, {"publicationId", "publication-new"}};
    socket->write(tlsFrame(QJsonDocument(stop).toJson(QJsonDocument::Compact)));
    auto ack = QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object();
    QCOMPARE(ack["messageType"], QJsonValue("PublicationQuiesceAck"));
    auto request = QJsonDocument::fromJson(preparePayload(encoded.value())).object();
    request["publicationId"] = wrongPublication ? "other" : "publication-new";
    request["configRevision"] = "revision-5"; request["expectedActualRevision"] = "revision-4";
    socket->write(tlsFrame(QJsonDocument(request).toJson(QJsonDocument::Compact)));
    if (wrongPublication) { QTRY_COMPARE_WITH_TIMEOUT(disconnected.size(), 1, 5000); QCOMPARE(service.actualRevision(), QString("revision-4")); return; }
    auto prepared = QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object();
    QCOMPARE(prepared["phase"], QJsonValue("prepared"));
    QCOMPARE(service.actualRevision(), QString("revision-4"));
    socket->write(tlsFrame(activatePayload(QJsonDocument(request).toJson(QJsonDocument::Compact))));
    auto applied = QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object();
    QCOMPARE(applied["phase"], QJsonValue("applied"));
    QCOMPARE(service.actualRevision(), QString("revision-5"));
    observations.requestPage("old-capture", oldStream); QTRY_COMPARE_WITH_TIMEOUT(pages.size(), 1, 5000);
    const auto records = pages[0][1].toJsonObject()["records"].toArray();
    QVERIFY(records.size() >= 2); QCOMPARE(records.last().toObject()["kind"], QJsonValue("gap"));
    QCOMPARE(records.last().toObject()["reason"], QJsonValue("captureStopped"));
    QVERIFY(!observations.status()["captureActive"].toBool());
    QVERIFY(observations.status()["streamId"].toString().isEmpty());
    QCOMPARE(pages[0][1].toJsonObject()["streamId"].toString(), oldStream);
    for (const auto &record : records) {
        QCOMPARE(record.toObject()["streamId"].toString(), oldStream);
        QCOMPARE(record.toObject()["context"].toObject()["configRevision"].toString(), QString("revision-4"));
    }
    client.disconnectFromScada(); QVERIFY(service.runtime().stop());
}

void RuntimeTests::patrolOutputRequiresNegotiatedCapability()
{
    QString error;
    const auto model = PowerCommForwarder::iec104Configuration({{"remoteAddress","127.0.0.1"},
        {"remotePort",2404},{"remoteCommonAddress",1},{"udpForward",true},
        {"udpRemoteAddress","127.0.0.1"},{"udpRemotePort",9300},{"stationId",1},
        {"pointsCsv","id,name,type,inputIoa,monitorIndex\np,开关,1,1,10\n"}}, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    for (int mode=0; mode<8; ++mode) {
        auto request=QJsonDocument::fromJson(preparePayload(QJsonDocument(model).toJson(QJsonDocument::Compact))).object();
        if(mode&1) request["requiredCapabilities"]=QJsonArray{"ev8000PointOutputV1"};
        auto welcome=configWelcome(); if(mode&2) welcome.negotiatedCapabilities.insert("ev8000PointOutputV1");
        QSet<QString> supported; if(mode&4) supported.insert("ev8000PointOutputV1");
        Scada::ManagedConfigService service; QByteArray receipt;
        QVERIFY(service.prepare(QJsonDocument(request).toJson(QJsonDocument::Compact), welcome, &receipt, {}, supported));
        const auto response=QJsonDocument::fromJson(receipt).object();
        if (mode==7) QCOMPARE(response["phase"],QJsonValue("prepared"));
        else QCOMPARE(response["errorCode"],QJsonValue("UNSUPPORTED_OPERATION"));
    }
}

void RuntimeTests::collectorCapturesOnlySourceSoeAndRejectsBindingMismatch()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    PowerCommForwarder::DurableEventQueue queue;
    QSignalSpy ready(&queue, &PowerCommForwarder::DurableEventQueue::ready);
    QVERIFY(queue.open(directory.filePath(QStringLiteral("events.db"))));
    QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 5000);
    QVERIFY(ready.first().first().toBool());

    ProjectModel model = project();
    ChannelDefinition output;
    output.id = {QStringLiteral("output")};
    output.name = QStringLiteral("mapped output");
    output.role = ChannelRole::Server;
    output.config = Iec104ServerConfig{};
    model.channels.append(output);
    PointDefinition source;
    source.id = {QStringLiteral("source")};
    source.name = QStringLiteral("source SOE");
    PointDefinition derived = source;
    derived.id = {QStringLiteral("derived")};
    derived.name = QStringLiteral("inverted status");
    model.points = {source, derived};
    PointBinding inputBinding = streamBinding(1);
    inputBinding.channelId = model.channels.first().id;
    inputBinding.pointId = source.id;
    PointBinding outputBinding = inputBinding;
    outputBinding.id = {QStringLiteral("output-binding")};
    outputBinding.channelId = output.id;
    outputBinding.pointId = derived.id;
    outputBinding.mode = BindingMode::DataOutput;
    model.bindings = {inputBinding, outputBinding};
    MappingGroupDefinition group;
    group.id = {QStringLiteral("inversion")};
    group.name = QStringLiteral("bool inversion");
    model.mappingGroups = {group};
    MappingRule mapping;
    mapping.id = {QStringLiteral("invert")};
    mapping.sourcePointId = source.id;
    mapping.targetPointId = derived.id;
    mapping.operation = MappingOperation::BoolInvert;
    mapping.groupId = group.id;
    model.mappings = {mapping};
    ForwardRule route;
    route.id = {QStringLiteral("route")};
    route.sourceChannelId = inputBinding.channelId;
    route.targetChannelId = output.id;
    route.mappingGroupId = group.id;
    model.forwardRules = {route};

    auto factory = std::make_shared<SimulatedFactory>();
    ProjectRuntime runtime;
    const auto loaded = runtime.load(model, {}, factory);
    QVERIFY2(loaded, qPrintable(loaded.error().message));
    Scada::SoeEventCollector collector;
    QVERIFY(collector.attach(&runtime, &queue, QStringLiteral("project-a"),
                             QStringLiteral("node-1"), QStringLiteral("revision-1")));
    QSignalSpy stored(&queue, &PowerCommForwarder::DurableEventQueue::eventStored);
    QSignalSpy failed(&collector, &Scada::SoeEventCollector::captureFailed);
    QVERIFY(runtime.start());
    QTRY_COMPARE(runtime.state(), ProjectRuntimeState::Running);
    auto *input = factory->endpoints.value(inputBinding.channelId.value);
    QVERIFY(input);
    EndpointDataEvent received;
    received.channelId = inputBinding.channelId;
    received.generation = input->generation();
    received.address = inputBinding.address;
    received.value = true;
    received.quality.protocolRawCode = QByteArray(1, char(0));
    received.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
    received.eventKind = PointEventKind::SequenceOfEvents;
    input->dataReceived(received);
    QTRY_VERIFY(runtime.pointStore()->value(derived.id).has_value());
    QCOMPARE(std::get<bool>(runtime.pointStore()->value(derived.id)->value), false);
    QTRY_COMPARE_WITH_TIMEOUT(stored.size(), 1, 5000);
    QCOMPARE(failed.size(), 0);
    QCOMPARE(collector.status().value(QStringLiteral("queuedEvents")).toString(), QStringLiteral("1"));
    QCOMPARE(collector.status().value(QStringLiteral("rejectedEvents")).toString(), QStringLiteral("0"));

    QSignalSpy pages(&queue, &PowerCommForwarder::DurableEventQueue::pageReady);
    queue.requestPage(QStringLiteral("source-only"));
    QTRY_COMPARE_WITH_TIMEOUT(pages.size(), 1, 5000);
    const auto items = pages.first().at(1).toJsonObject().value(QStringLiteral("items")).toArray();
    QCOMPARE(items.size(), 1);
    const auto persisted = items.first().toObject().value(QStringLiteral("event")).toObject();
    QCOMPARE(persisted.value(QStringLiteral("pointId")).toString(), source.id.value);
    QCOMPARE(persisted.value(QStringLiteral("bindingId")).toString(), inputBinding.id.value);

    // An unmapped event claiming the wrong point must still fail strict source projection.
    auto mismatched = streamEvent(inputBinding, 3, received.generation, true);
    mismatched.current.pointId = derived.id;
    mismatched.current.eventKind = PointEventKind::SequenceOfEvents;
    QVERIFY(runtime.pointStore()->update(mismatched.current, mismatched.propagation));
    QTRY_COMPARE(failed.size(), 1);
    QCOMPARE(failed.first().first().toString(), QStringLiteral("SOURCE_BINDING_MISMATCH"));
    QCOMPARE(collector.status().value(QStringLiteral("queuedEvents")).toString(), QStringLiteral("1"));
    QCOMPARE(collector.status().value(QStringLiteral("rejectedEvents")).toString(), QStringLiteral("1"));
    QCOMPARE(stored.size(), 1);
    QVERIFY(runtime.stop());
}

void RuntimeTests::metricsUseMonotonicWindowsAndPreserveRestartCounters()
{
    PowerCommForwarder::RuntimeMetrics metrics;
    metrics.reset();
    ChannelStatisticsSnapshot channel;
    channel.channelId={"input"};channel.generation=1;
    channel.receivedPointCount=9007199254740993ULL;
    channel.transmittedPointCount=10;channel.receivedByteCount=100;channel.transmittedByteCount=50;
    metrics.sample(0,"2026-10-02T00:00:00.000Z",{channel});
    QCOMPARE(metrics.summary(0,true).value("status").toString(),QString("warmup"));
    QVERIFY(metrics.summary(0,true).value("rates").isNull());
    QCOMPARE(metrics.summary(0,true).value("counters").toObject().value("receivedPoints").toString(),QString("9007199254740993"));
    const auto epoch=metrics.epoch();
    for (int tick=1;tick<=20;++tick) {
        channel.generation=quint64(tick+1);
        channel.receivedPointCount+=10;channel.transmittedPointCount+=2;
        channel.receivedByteCount+=100;channel.transmittedByteCount+=50;
        metrics.sample(tick*1000,QString("sample-%1").arg(tick),{channel});
    }
    QCOMPARE(metrics.epoch(),epoch);
    const auto measured=metrics.summary(20500,true);
    QCOMPARE(measured.value("status").toString(),QString("measured"));
    QCOMPARE(measured.value("elapsedWindowMs").toInteger(),qint64(10000));
    QCOMPARE(measured.value("sampleAgeMs").toInteger(),qint64(500));
    QCOMPARE(measured.value("rates").toObject().value("receivedPointsPerSecond").toDouble(),10.0);
    QCOMPARE(measured.value("rates").toObject().value("submittedPointsPerSecond").toDouble(),2.0);
    QCOMPARE(metrics.channel("input").value("rates").toObject(),measured.value("rates").toObject());
    for (int read=0;read<20;++read) QCOMPARE(metrics.summary(20500,true),measured);
    channel.receivedPointCount+=150;channel.transmittedPointCount+=30;
    channel.receivedByteCount+=1500;channel.transmittedByteCount+=750;
    metrics.sample(35000,"delayed-tick",{channel});
    const auto delayed=metrics.summary(35000,true);
    QCOMPARE(delayed.value("elapsedWindowMs").toInteger(),qint64(15000));
    QCOMPARE(delayed.value("rates").toObject().value("receivedPointsPerSecond").toDouble(),10.0);
    metrics.sample(35000,"duplicate",{channel});
    QCOMPARE(metrics.summary(35000,true),delayed);
}

void RuntimeTests::metricsResetAndDetectAggregateOverflow()
{
    PowerCommForwarder::RuntimeMetrics metrics;
    metrics.reset();
    metrics.sample(0,"idle",{});
    QCOMPARE(metrics.summary(0,false).value("status").toString(),QString("no-runtime"));
    QCOMPARE(metrics.summary(0,true).value("status").toString(),QString("idle"));
    QVERIFY(metrics.summary(0,true).value("rates").isNull());
    ChannelStatisticsSnapshot first;first.channelId={"one"};first.receivedPointCount=100;
    metrics.reset();metrics.sample(1000,"baseline",{first});
    const auto before=metrics.epoch();
    first.receivedPointCount=110;metrics.sample(2000,"observed",{first});
    QVERIFY(metrics.summary(2000,true).value("rates").isObject());
    first.receivedPointCount=3;metrics.sample(3000,"counter-reset",{first});
    QVERIFY(metrics.epoch().toULongLong()>before.toULongLong());
    QCOMPARE(metrics.summary(3000,true).value("status").toString(),QString("warmup"));
    QCOMPARE(metrics.summary(3000,true).value("elapsedWindowMs").toInteger(),qint64(0));
    QVERIFY(metrics.summary(3000,true).value("rates").isNull());
    const auto resetEpoch=metrics.epoch();
    metrics.reset();metrics.sample(4000,"new-host-same-counters",{first});
    QVERIFY(metrics.epoch().toULongLong()>resetEpoch.toULongLong());
    ChannelStatisticsSnapshot second;second.channelId={"two"};second.receivedPointCount=1;
    first.receivedPointCount=std::numeric_limits<quint64>::max();
    metrics.reset();metrics.sample(5000,"overflow",{first,second});
    const auto overflow=metrics.summary(5000,true);
    QCOMPARE(overflow.value("status").toString(),QString("overflow"));
    QVERIFY(overflow.value("counterOverflow").toBool());
    QVERIFY(overflow.value("counters").isNull());
    QVERIFY(overflow.value("rates").isNull());
    PowerCommForwarder::RuntimeMetrics epochs;
    for (int step=0;step<123;++step) epochs.reset();
    QCOMPARE(epochs.epoch(),QString("123"));
}

void RuntimeTests::protocolControlCliGuards(){
    QTemporaryDir dir;QVERIFY(dir.isValid());const auto file=dir.filePath("control.sqlite");
    const QList<QStringList> cases{
        {"--control-protocol-journal",file},
        {"--scada-host","localhost","--control-protocol-journal","relative.sqlite"},
        {"--scada-host","localhost","--control-protocol-journal",dir.path()},
        {"--scada-host","localhost","--control-protocol-journal",file,"--control-simulation-journal",file},
        {"--management-port","0","--scada-host","localhost","--control-protocol-journal",file}};
    for(const auto &args:cases){QProcess process;process.start(QStringLiteral(FORWARDER_EXECUTABLE),args);QVERIFY(process.waitForFinished(5000));
        QCOMPARE(process.exitCode(),2);QVERIFY(process.readAllStandardError().contains("Protocol control requires"));QVERIFY(!QFile::exists(file));}
}

void RuntimeTests::observationRetentionCliGuards(){
    QTemporaryDir dir;QVERIFY(dir.isValid());const auto snapshot=dir.filePath("applied.json");
    const QStringList managed{"--managed-snapshot",snapshot,"--managed-node-id","node-1","--managed-authority-id","scada-test"};
    const QList<QStringList> wrongModes{
        {"--observation-max-records","2097152"},
        {"--project",snapshot,"--observation-max-bytes","2147483648"},
        managed+QStringList{"--authority-action","status","--observation-max-records","1"},
        managed+QStringList{"--management-port","0","--observation-max-bytes","65536"}};
    for(const auto &args:wrongModes){QProcess process;process.start(QStringLiteral(FORWARDER_EXECUTABLE),args);
        QVERIFY(process.waitForFinished(5000));QCOMPARE(process.exitCode(),2);
        QVERIFY(process.readAllStandardError().contains("Observation retention options require"));}
    const QList<QStringList> invalidBudgets{
        {"--observation-max-records","0"},{"--observation-max-records","2097153"},
        {"--observation-max-records","999999999999999999999999999999"},
        {"--observation-max-records","+1"},{"--observation-max-records"," 1"},
        {"--observation-max-bytes","65535"},{"--observation-max-bytes","2147483649"},
        {"--observation-max-bytes","-1"},{"--observation-max-bytes","2GiB"}};
    for(const auto &budget:invalidBudgets){QProcess process;process.start(QStringLiteral(FORWARDER_EXECUTABLE),managed+budget);
        QVERIFY(process.waitForFinished(5000));QCOMPARE(process.exitCode(),2);
        QVERIFY(process.readAllStandardError().contains("Observation retention budget is invalid"));}
    QVERIFY(!QFile::exists(snapshot));QVERIFY(!QFile::exists(dir.filePath("authority.json")));
}

void RuntimeTests::managedProtocolControl_data(){
    QTest::addColumn<int>("mode");QTest::newRow("success-and-duplicate")<<0;QTest::newRow("execute-revoked")<<1;
    QTest::newRow("disconnect-at-execute")<<2;QTest::newRow("wrong-execution-grant")<<3;QTest::newRow("select-timeout")<<4;
    QTest::newRow("configuration-interleaving")<<5;QTest::newRow("feedback-not-enabled")<<6;QTest::newRow("default-disabled")<<7;
    QTest::newRow("protocol-feedback-capability")<<8;QTest::newRow("protocol-feedback-fabricated-sample")<<9;
    QTest::newRow("protocol-feedback-missing-baseline")<<10;QTest::newRow("protocol-feedback-system-rejected")<<11;
    QTest::newRow("protocol-feedback-scene-rejected")<<12;
    QTest::newRow("protocol-feedback-window-expires-before-execute")<<13;
    QTest::newRow("manual-protocol-scene-capability")<<14;
    QTest::newRow("automatic-protocol-explicit-capability")<<15;
    QTest::newRow("automatic-protocol-default-disabled")<<16;
    QTest::newRow("journal-query-and-release")<<17;
    QTest::newRow("release-authorization-denied")<<18;
    QTest::newRow("release-authorization-mismatch")<<19;
    QTest::newRow("release-default-disabled")<<20;
    QTest::newRow("journal-wrong-request-digest")<<21;
    QTest::newRow("journal-absent-is-not-unsent")<<22;
    QTest::newRow("release-authorization-timeout")<<23;
    QTest::newRow("managed-ti50-approved-and-independent-feedback")<<24;
    QTest::newRow("managed-ti50-default-disabled")<<25;
    QTest::newRow("managed-ti50-capability-absent")<<26;
    QTest::newRow("managed-ti50-execute-revoked")<<27;
    QTest::newRow("managed-ti50-ignores-self-approval")<<28;
    QTest::newRow("managed-ti50-off-step-rejected")<<29;
    QTest::newRow("managed-direct-ti45-approved-and-feedback")<<30;
    QTest::newRow("managed-direct-default-disabled")<<31;
    QTest::newRow("managed-direct-capability-absent")<<32;
    QTest::newRow("managed-direct-grant-denied")<<33;
    QTest::newRow("managed-direct-ti50-approved-and-feedback")<<34;
    QTest::newRow("managed-direct-ti50-typed-capability-absent")<<35;
    QTest::newRow("managed-direct-peer-lost-before-grant")<<36;
}
void RuntimeTests::managedProtocolControl(){
    QFETCH(int,mode);
    const bool direct=mode>=30, typed=(mode>=24&&mode<=29)||mode==34||mode==35;
    const bool releaseMode=mode>=17&&mode<=23, checkFeedback=mode==8||typed||direct;
    const bool allowedDirect=direct&&mode!=31&&mode!=32&&mode!=35;
    const bool expectsFeedback=mode==8||mode==24||mode==30||mode==34;
    const int expectedPhases=direct?1:2;
    const int feedbackType=typed?13:1;
    const int simulatorPointType=typed?PointType::YC:PointType::YX;
    if(!QSslSocket::supportsSsl()||QStandardPaths::findExecutable("openssl").isEmpty())QSKIP("TLS/OpenSSL unavailable");
    QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(makeTestCertificate(directory.path(),"localhost"));QVERIFY(makeTestCertificate(directory.path(),"client"));
    QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));const auto port=probe.serverPort();probe.close();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(200,simulatorPointType,false,18.0f);device.setTypedCommandMapping(100,typed?50:45,200,feedbackType,!direct);device.start("127.0.0.1",port);
    QSignalSpy wire(&device,&PowerComm::Iec104::Iec104Server::commandReceived);
    auto model=project();auto &config=std::get<Iec104ClientConfig>(model.channels[0].config);config.port=port;config.automaticGeneralInterrogation=false;
    auto binding=streamBinding(1);binding.channelId={"input"};PointDefinition point;point.id=binding.pointId;point.name="position";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};model.bindings={binding};
    if(typed||direct){
        binding.address=Iec104Address{202,quint8(feedbackType)};
        if(typed){point.kind=PointKind::Measurement;point.valueType=ValueType::Real;point.unit="degC";}
        model.bindings={binding};model.points={point};
    }
    // The executor's simulated mapping updates IOA 200. Model IOA 201
    // separately so protocol completion cannot masquerade as device feedback.
    auto feedbackBinding=streamBinding(2);feedbackBinding.channelId={"input"};feedbackBinding.address=Iec104Address{201,quint8(feedbackType)};
    PowerComm::Iec104::Iec104Client master;
    QSignalSpy forwarded(&master,&PowerComm::Iec104::Iec104Client::yxDataReceived);
    QSignalSpy forwardedAnalog(&master,&PowerComm::Iec104::Iec104Client::ycDataReceived);
    const auto &samples=typed?forwardedAnalog:forwarded;
    quint16 outputPort=0;
    if(checkFeedback){
        auto feedbackPoint=point;feedbackPoint.id=feedbackBinding.pointId;feedbackPoint.name="independent position";
        if(typed){feedbackPoint.kind=PointKind::Measurement;feedbackPoint.valueType=ValueType::Real;}
        model.points.append(feedbackPoint);model.bindings.append(feedbackBinding);
        auto derived=feedbackPoint;derived.id={"forwarded-position"};model.points.append(derived);
        QTcpServer outputProbe;QVERIFY(outputProbe.listen(QHostAddress::LocalHost,0));
        outputPort=outputProbe.serverPort();
        Iec104ServerConfig listener;listener.listenAddress="127.0.0.1";listener.port=outputPort;listener.commonAddress=11;
        listener.clockSynchronizationEnabled=false;
        ChannelDefinition output;output.id={"output"};output.name="upstream monitoring";
        output.role=ChannelRole::Server;output.protocol=ProtocolKind::Iec104;output.config=listener;
        model.channels.append(output);
        PointBinding outgoing;outgoing.id={"output-binding"};outgoing.pointId=derived.id;outgoing.channelId=output.id;
        outgoing.mode=BindingMode::DataOutput;outgoing.address=Iec104Address{301,quint8(feedbackType)};model.bindings.append(outgoing);
        MappingGroupDefinition group;group.id={"feedback-group"};group.name="position feedback";model.mappingGroups={group};
        MappingRule map;map.id={"feedback-map"};map.groupId=group.id;map.sourcePointId=feedbackPoint.id;
        map.targetPointId=derived.id;map.operation=MappingOperation::Direct;model.mappings={map};
        ForwardRule route;route.id={"feedback-route"};route.sourceChannelId=feedbackBinding.channelId;
        route.targetChannelId=output.id;route.mappingGroupId=group.id;model.forwardRules={route};
    }
    const auto bytes=ProjectModelJsonCodec::encode(model);QVERIFY(bytes);Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(bytes.value()),&prepared));
    const auto snapshot=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(snapshot).save(prepared));Scada::ManagedConfigService service(5000,snapshot);
    QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);
    QString restoreError;QVERIFY2(service.restore(u"node-1",{},&restoreError),qPrintable(restoreError));QTRY_COMPARE(restored.size(),1);QVERIFY(restored[0][0].toBool());
    QTRY_COMPARE(service.runtime().channelManager()->state({"input"}),ChannelState::Running);
    if(typed||direct)device.setPointValue(202,simulatorPointType,false,18.0f,0,true);
    else {
        const auto event=streamEvent(binding,1,5,false);
        QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));
    }
    QTRY_COMPARE(service.pointSource()->latest().size(),1);
    if(checkFeedback){
        master.setAutoReconnect(false);master.setAsduAddr(11);master.connectTo("127.0.0.1",outputPort);
        QTRY_COMPARE(master.state(),PowerComm::Iec104::Iec104Client::Connected);
        device.setPointValue(201,simulatorPointType,false,18.0f,0,true);
        QTRY_COMPARE(service.pointSource()->latest().size(),2);
        QTRY_COMPARE(samples.size(),1);
        QCOMPARE(samples.first().at(0).toUInt(),quint32(301));
        if(typed)QCOMPARE(samples.first().at(1).toFloat(),18.0f);
        else QVERIFY(!samples.first().at(1).toBool());
    }
    QSslServer server;server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));QVERIFY(server.listen(QHostAddress::LocalHost,0));QPointer<QSslSocket> socket;
    connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket*>(server.nextPendingConnection());});
    Scada::ManagedScadaTlsClient client;const auto journal=directory.filePath("protocol.sqlite");if(mode!=7)QVERIFY(client.setProtocolControlJournal(journal));
    QVERIFY(client.setProtocolControlOptions(mode==15,releaseMode&&mode!=20,typed&&mode!=25,direct&&mode!=31));
    auto hello=handshakeHello();hello.appliedConfigRevision="revision-4";hello.capabilities.unite({"capabilityNegotiationV1","controlContextV1","controlProtocolV1"});hello.supportedValueKinds.insert("singlePoint");
    if(mode>=8)hello.capabilities.insert("controlProtocolFeedbackV1");
    if(mode>=14&&mode<=16)hello.capabilities.insert("controlProtocolSceneV1");
    if(mode==15||mode==16)hello.capabilities.insert("controlAutomaticProtocolV1");
    if(typed&&mode!=25)hello.capabilities.insert("controlTypedDeviceV2");
    if(direct&&mode!=31)hello.capabilities.insert("controlManagedDirectV1");
    if(typed)hello.supportedValueKinds.insert("float64");
    if(releaseMode)hello.capabilities.unite({"controlProtocolJournalQueryV1","controlProtocolReleaseV1"});
    QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",testTlsConfiguration(directory.path(),"client","localhost"),hello,&service));
    QTRY_VERIFY(socket);QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();
    welcome["projects"]=QJsonArray{QJsonObject{{"projectId","project-a"},{"expectedConfigRevision","revision-4"}}};welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","controlContextV1","controlProtocolV1"};
    if(mode>=8)welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","controlContextV1","controlProtocolFeedbackV1","controlProtocolV1"};
    if(mode>=14){auto list=welcome["negotiatedCapabilities"].toArray();if(mode<=16)list.append("controlProtocolSceneV1");if(mode==15||mode==16)list.append("controlAutomaticProtocolV1");if(releaseMode){list.append("controlProtocolJournalQueryV1");list.append("controlProtocolReleaseV1");}
        if(typed&&mode!=25&&mode!=26&&mode!=35)list.append("controlTypedDeviceV2");
        if(direct&&mode!=31&&mode!=32)list.append("controlManagedDirectV1");
        QStringList sorted;for(const auto &v:list)sorted.append(v.toString());sorted.sort();welcome["negotiatedCapabilities"]=QJsonArray::fromStringList(sorted);}
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    if(mode==7){QTRY_VERIFY(socket->state()==QAbstractSocket::UnconnectedState);QVERIFY(!client.protocolControlReady());QCOMPARE(wire.size(),0);return;}
    QJsonObject begin,end;for(int i=0;i<4;++i){auto message=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();if(message["messageType"]==QJsonValue("BeginPointSnapshot"))begin=message;if(message["messageType"]==QJsonValue("EndPointSnapshot"))end=message;}
    QVERIFY(!end.isEmpty());QTRY_VERIFY(client.protocolControlReady());QVERIFY(!client.setProtocolControlJournal("changed"));
    QJsonObject ack{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DataAck"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId",hello.instanceId},{"configRevision","revision-4"},
        {"streamId",begin["streamId"]},{"streamKind","point"},{"sessionEpoch","7"},{"nextSequence",begin["nextSequence"]},{"level","received"},{"checkpointId",QJsonValue::Null},{"committedConsumers",QJsonArray{}}};
    socket->write(tlsFrame(QJsonDocument(ack).toJson(QJsonDocument::Compact)));
    const QString sourceGeneration=(typed||direct)
        ?QString::number(service.pointSource()->latest().value(binding.pointId.value).propagation.originGeneration)
        :QStringLiteral("5");
    const auto now=QDateTime::currentDateTimeUtc();
    // Release cases wait for expiry after a completed command. Journal-only
    // cases must not race a synthetic two-second timeout under parallel load.
    const auto commandDeadline=now.addSecs(releaseMode&&mode!=21&&mode!=22?5:20);QJsonObject target{{"targetId","target-1"},{"equipmentId","fan-1"},{"nodeId","node-1"},{"pointId","point-1"},{"targetBindingId","binding-1"},
        {"action","close"},{"parameterType","none"},{"minimum",""},{"maximum",""},{"approvalRequired",false},{"configRevision","revision-4"},{"sourceGeneration",sourceGeneration},{"enabled",true},{"executionMode","protocol"},
        {"protocolControl",QJsonObject{{"schemaVersion",1},{"kind","iec104Single"},{"channelId","input"},{"commonAddress",1},{"ioa",100},{"close",true},{"selectBeforeExecute",!direct}}}};
    if(mode==6||mode>=8)target["feedback"]=QJsonObject{{"pointId","feedback"},{"bindingId","feedback-binding"},{"sourceGeneration","5"},{"expectedValue",true},{"timeoutMillis",mode==13?1000:5000}};
    if(checkFeedback){
        auto feedback=target["feedback"].toObject();
        feedback["pointId"]=feedbackBinding.pointId.value;feedback["bindingId"]=feedbackBinding.id.value;
        feedback["sourceGeneration"]=QString::number(service.pointSource()->latest().value(feedbackBinding.pointId.value).propagation.originGeneration);
        target["feedback"]=feedback;
    }
    QJsonObject command{{"schemaVersion",1},{"projectId","project-a"},{"commandId","command-1"},{"idempotencyKey","key-1"},{"target",target},{"parameter",QJsonObject{{"type","none"},{"value",""}}},
        {"actor",QJsonObject{{"actorId","operator-1"},{"sessionId","11111111-1111-4111-8111-111111111111"},{"authzVersion","1"}}},{"approver",QJsonObject{{"actorId",""},{"sessionId",""},{"authzVersion","0"}}},
        {"deadline",commandDeadline.toString(Qt::ISODateWithMs)},{"createdAt",now.toString(Qt::ISODateWithMs)},{"updatedAt",now.toString(Qt::ISODateWithMs)},{"approvedAt",QJsonValue::Null},
        {"executionGeneration","7"},{"rowVersion","1"},{"status","dispatching"},{"reasonCode",""},{"archived",false}};
    if(mode==6||mode>=8)command["feedbackEvidence"]=QJsonObject{{"armedAt",now.toString(Qt::ISODateWithMs)},{"protocolCompletedAt",""},
        {"deadline",std::min(commandDeadline,now.addSecs(mode==13?1:5)).toString(Qt::ISODateWithMs)},{"streamId","input-stream"},{"baselineSeconds",QString::number(now.toSecsSinceEpoch())},{"baselineNanos",0},{"sample",QJsonObject{}}};
    if(mode==9){auto e=command["feedbackEvidence"].toObject();e["sample"]=QJsonObject{{"value",true}};command["feedbackEvidence"]=e;}
    if(mode==10)command.remove("feedbackEvidence");
    if(mode==11){auto actor=command["actor"].toObject();actor["subjectType"]="system";actor["sessionId"]="";command["actor"]=actor;}
    if(mode==12)command["idempotencyKey"]="s.fan.11111111111111111111111111111111.0";
    if(mode>=14&&mode<=16){command["commandId"]=command["idempotencyKey"]="s.fan.11111111111111111111111111111111.0";
        if(mode==15||mode==16){auto actor=command["actor"].toObject();actor["subjectType"]="system";actor["sessionId"]="";command["actor"]=actor;}}
    if(typed){
        auto feedback=target["feedback"].toObject();feedback.remove("expectedValue");
        feedback["predicate"]=QJsonObject{{"kind","range"},{"value",""},{"minimum","0.1"},{"maximum","0.1"}};
        feedback["expectedSource"]="parameter";target["feedback"]=feedback;
        target["action"]="setpoint";target["approvalRequired"]=true;target["parameterType"]="decimal";target["minimum"]="16";target["maximum"]="30";
        target["operation"]=QJsonObject{{"name","temperature setting"},{"unit","degC"},{"step","0.5"},{"choices",QJsonArray{}},{"maximumAgeMillis",0}};
        target["protocolControl"]=QJsonObject{{"schemaVersion",2},{"kind","iec104Typed"},{"channelId","input"},{"commonAddress",1},
            {"ioa",100},{"selectBeforeExecute",!direct},{"typeId",50},{"valueSource","parameter"},{"value",""},{"scale","1"},{"offset","0"}};
        const QString value=mode==29?QStringLiteral("22.25"):QStringLiteral("22.5");
        command["target"]=target;command["schemaVersion"]=2;command["parameter"]=QJsonObject{{"type","decimal"},{"value",value}};
        command["approver"]=mode==28?command["actor"]:QJsonValue(QJsonObject{{"actorId","reviewer-1"},
            {"sessionId","22222222-2222-4222-8222-222222222222"},{"authzVersion","2"}});
        command["approvedAt"]=now.toString(Qt::ISODateWithMs);
        command["wireValue"]=PowerComm::ControlWire::typedControlValue(target["protocolControl"].toObject(),target["operation"].toObject(),value);
        QVERIFY(!command["wireValue"].toObject().isEmpty());
    }
    if(direct&&!typed){
        target["approvalRequired"]=true;command["target"]=target;
        command["approver"]=QJsonObject{{"actorId","reviewer-1"},
            {"sessionId","22222222-2222-4222-8222-222222222222"},{"authzVersion","2"}};
        command["approvedAt"]=now.toString(Qt::ISODateWithMs);
    }
    QJsonObject identity;for(const auto key:{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline"})identity[key]=command[key];
    if(typed)identity["wireValue"]=command["wireValue"];
    command["requestSha256"]=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
    const auto generation=service.runtime().channelManager()->statistics({"input"}).value().generation;
    PowerComm::ControlWire::Execution execution{"project-a",command["commandId"].toString(),"node-1","input","revision-4","binding-1",sourceGeneration,7,generation,1,100,!typed,commandDeadline,command};
    QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId","project-a"},{"commandId",command["commandId"]},{"nodeId","node-1"},{"instanceId",hello.instanceId},{"sessionEpoch","7"},
        {"channelGeneration",QString::number(generation)},{"executionSha256",QString::fromLatin1(execution.digest().toHex())},{"command",command}};
    QCOMPARE(bool(PowerComm::ControlWire::requestExecution(request)),!direct&&mode!=9&&mode!=10);
    if(direct){
        const auto e=PowerComm::ControlWire::requestExecution(request,false,true);
        QVERIFY(e&&e->managedDirect());QVERIFY(!PowerComm::ControlWire::requestExecution(request,true));
        QVERIFY(PowerComm::ControlWire::challenge(*e,hello.instanceId,"select",command["requestSha256"].toString()).isEmpty());
    }
    socket->write(tlsFrame(QJsonDocument(request).toJson(QJsonDocument::Compact)));
    if(mode==6||mode==16||(mode>=9&&mode<=12)||mode==25||mode==26||mode==28||mode==29||(direct&&!allowedDirect)){
        QTRY_VERIFY(!client.isReady());QCOMPARE(wire.size(),0);return;
    }
    for(int phase=0;phase<expectedPhases;++phase){const auto check=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
        QVERIFY(PowerComm::ControlWire::checkMatchesRequest(check,request));QCOMPARE(check["phase"].toString(),direct||phase?QStringLiteral("execute"):QStringLiteral("select"));
        if(mode==36){
            socket->disconnectFromHost();
            QTRY_VERIFY(!client.protocolControlReady());QCOMPARE(wire.size(),0);
            using namespace PowerCommForwarder::Infrastructure;
            ProtocolControlRepository afterDisconnect(journal);
            QVERIFY(afterDisconnect.initializeAndRecover());
            const auto locked=afterDisconnect.find(u"project-a",u"command-1");
            QVERIFY(locked.record);QCOMPARE(locked.record->state,ProtocolControlState::ResultUnknown);
            QCOMPARE(locked.record->selectionRequestId,quint64(0));
            QVERIFY(PowerComm::ControlWire::validJournalRecord(protocolControlRecordToJson(*locked.record)));
            return;
        }
        if(mode==4)break;
        if(phase==1&&(mode==2||mode==5)){
            if(mode==2)socket->disconnectFromHost();else socket->write(tlsFrame(preparePayload(bytes.value())));
            QTRY_VERIFY(!client.isReady());QCOMPARE(wire.size(),1);
            PowerCommForwarder::Infrastructure::ProtocolControlRepository recovered(journal);QVERIFY(recovered.initializeAndRecover());
            QCOMPARE(recovered.find(u"project-a",u"command-1").record->state,PowerCommForwarder::Infrastructure::ProtocolControlState::ResultUnknown);return;
        }
        if(mode==13&&phase==1)QTest::qWait(1100);
        auto grant=check;grant["messageType"]="ProtocolControlAuthorizationResult";grant["authorized"]=!(((mode==1||mode==27)&&phase==1)||mode==33);
        grant["grantUntil"]=grant["authorized"].toBool()?QDateTime::currentDateTimeUtc().addMSecs(1000).toString(Qt::ISODateWithMs):QString{};
        if(mode==3&&phase==1)grant["executionSha256"]=QString(64,'0');socket->write(tlsFrame(QJsonDocument(grant).toJson(QJsonDocument::Compact)));
    }
    const auto result=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(PowerComm::ControlWire::resultMatchesRequest(result,request));
    const bool success=mode==0||mode==8||(mode>=14&&mode<=23)||mode==24||mode==30||mode==34;
    const bool rejectedBeforeSend=mode==4;
    QCOMPARE(result["state"].toString(),success?QStringLiteral("protocol_completed"):rejectedBeforeSend?QStringLiteral("rejected"):QStringLiteral("result_unknown"));
    QVERIFY(result["persisted"].toBool());QCOMPARE(wire.size(),success?expectedPhases:(rejectedBeforeSend||mode==33)?0:1);
    if(expectsFeedback){
        QTest::qWait(50);
        QVERIFY(buffer.isEmpty());QCOMPARE(socket->bytesAvailable(),qint64(0));
        QCOMPARE(samples.size(),1); // Protocol confirmation must not create a telemetry sample.
        device.setPointValue(201,simulatorPointType,true,22.5f,0,true);
        const auto frame=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
        QCOMPARE(frame["messageType"],QJsonValue("PointUpdateBatch"));
        QCOMPARE(frame["streamId"],begin["streamId"]);
        const auto updates=frame["updates"].toArray();
        QCOMPARE(updates.size(),1);
        const auto updated=updates.first().toObject();
        QCOMPARE(updated["pointId"],QJsonValue(feedbackBinding.pointId.value));
        QCOMPARE(updated["bindingId"],QJsonValue(feedbackBinding.id.value));
        QCOMPARE(updated["sourceGeneration"],target["feedback"].toObject()["sourceGeneration"]);
        const auto sample=service.pointSource()->latest().value(feedbackBinding.pointId.value);
        if(typed)QCOMPARE(std::get<double>(sample.current.value),22.5);
        else QVERIFY(std::get<bool>(sample.current.value));
        QTRY_COMPARE(samples.size(),2);
        QCOMPARE(samples.last().at(0).toUInt(),quint32(301));
        if(typed)QCOMPARE(samples.last().at(1).toFloat(),22.5f);
        else QVERIFY(samples.last().at(1).toBool());
        QCOMPARE(wire.size(),expectedPhases); // Feedback must not produce another command.
        if(direct){
            // Fresh duplicate delivery cannot replay the device operation.
            socket->write(tlsFrame(QJsonDocument(request).toJson(QJsonDocument::Compact)));
            const auto replay=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
            QVERIFY(PowerComm::ControlWire::resultMatchesRequest(replay,request));
            QCOMPARE(replay["state"],QJsonValue("result_unknown"));
            QCOMPARE(wire.size(),1);
            client.disconnectFromScada();
            PowerCommForwarder::Infrastructure::ProtocolControlRepository restoredJournal(journal);
            QVERIFY(restoredJournal.initializeAndRecover());
            const auto original=restoredJournal.find(u"project-a",u"command-1");
            QVERIFY(original.record);QCOMPARE(original.record->selectionRequestId,quint64(0));
            QCOMPARE(original.record->state,PowerCommForwarder::Infrastructure::ProtocolControlState::ProtocolCompleted);
            QVERIFY(PowerComm::ControlWire::validJournalRecord(PowerCommForwarder::Infrastructure::protocolControlRecordToJson(*original.record)));
            return;
        }
    }
    if(mode==0){socket->write(tlsFrame(QJsonDocument(request).toJson(QJsonDocument::Compact)));const auto replay=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
        QVERIFY(PowerComm::ControlWire::resultMatchesRequest(replay,request));QCOMPARE(replay["state"].toString(),QStringLiteral("result_unknown"));QCOMPARE(replay["reasonCode"].toString(),QStringLiteral("CONTROL_PRIOR_COMPLETION_REQUIRES_QUERY"));QCOMPARE(wire.size(),2);}
    if(releaseMode){
        using namespace PowerComm::ControlWire;
        QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlJournalQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"projectId","project-a"},{"commandId","command-1"},{"nodeId","node-1"},{"instanceId",hello.instanceId},{"sessionEpoch","7"},{"requestSha256",command["requestSha256"]}};
        if(mode==21)query["requestSha256"]=QString(64,'d');if(mode==22)query["commandId"]="absent-command";
        socket->write(tlsFrame(QJsonDocument(query).toJson(QJsonDocument::Compact)));
        const auto journalResult=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(journalResultMatchesRequest(journalResult,query));
        if(mode==21||mode==22){QVERIFY(!journalResult["found"].toBool());QCOMPARE(journalResult["available"].toBool(),mode==22);QCOMPARE(wire.size(),2);client.disconnectFromScada();return;}
        QVERIFY(journalResult["found"].toBool());const auto record=journalResult["record"].toObject();QVERIFY(validJournalRecord(record));QVERIFY(!record["released"].toBool());
        const auto originalRecord=record;QTest::qWait(int(std::max<qint64>(0,QDateTime::currentDateTimeUtc().msecsTo(commandDeadline)))+20);
        auto release=query;release["messageType"]="ProtocolControlReleaseRequest";release["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
        release["releaseId"]="release-1";release["reviewVersion"]="1";release["expectedJournalVersion"]=journalResult["journalVersion"];release["expectedJournalSha256"]=journalResult["journalSha256"];
        release["releaseSha256"]=QString(64,'c');release["deadline"]=QDateTime::currentDateTimeUtc().addSecs(120).toString(Qt::ISODateWithMs);
        socket->write(tlsFrame(QJsonDocument(release).toJson(QJsonDocument::Compact)));
        if(mode==20){QTRY_VERIFY(!client.isReady());QCOMPARE(wire.size(),2);return;}
        const auto check=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(validReleaseAuthorizationCheck(check));
        if(mode!=23){auto grant=check;grant["messageType"]="ProtocolControlReleaseAuthorizationResult";grant["authorized"]=mode!=18;
            grant["grantUntil"]=mode==18?QString{}:QDateTime::currentDateTimeUtc().addMSecs(1000).toString(Qt::ISODateWithMs);
            if(mode==19)grant["releaseSha256"]=QString(64,'f');socket->write(tlsFrame(QJsonDocument(grant).toJson(QJsonDocument::Compact)));}
        const auto released=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(releaseResultMatchesRequest(released,release));QCOMPARE(released["released"].toBool(),mode==17);QCOMPARE(wire.size(),2);
        if(mode==17){const auto persisted=released["record"].toObject();QCOMPARE(persisted["state"],originalRecord["state"]);QCOMPARE(persisted["payloadBase64"],originalRecord["payloadBase64"]);
            release["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);release["reviewVersion"]="2";release["releaseSha256"]=QString(64,'e');
            socket->write(tlsFrame(QJsonDocument(release).toJson(QJsonDocument::Compact)));const auto duplicate=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(releaseResultMatchesRequest(duplicate,release));QCOMPARE(duplicate["record"].toObject(),persisted);QCOMPARE(wire.size(),2);}
        else {socket->write(tlsFrame(QJsonDocument(query).toJson(QJsonDocument::Compact)));const auto untouched=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(journalResultMatchesRequest(untouched,query));QCOMPARE(untouched["record"].toObject(),originalRecord);}
    }
    client.disconnectFromScada();QVERIFY(!client.protocolControlReady());
}

void RuntimeTests::managedTlsPointSnapshotAndIncrementRespectAckBoundary_data()
{
    QTest::addColumn<bool>("compact");
    QTest::addColumn<int>("coverageMode");
    QTest::newRow("legacy") << false << 0;
    QTest::newRow("compact") << true << 0;
    QTest::newRow("coverage-late-first") << false << 1;
    QTest::newRow("coverage-all-missing") << false << 2;
}

void RuntimeTests::managedTlsPointSnapshotAndIncrementRespectAckBoundary()
{
    QFETCH(bool, compact);
    QFETCH(int, coverageMode);
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("client")));

    ProjectModel model = project();
    PointBinding binding = streamBinding(1);
    binding.channelId = {QStringLiteral("input")};
    PointDefinition point;
    point.id = binding.pointId;
    point.name = QStringLiteral("status");
    point.kind = PointKind::Status;
    point.valueType = ValueType::Boolean;
    model.points.append(point);
    model.bindings.append(binding);
    auto missing = streamBinding(2); missing.channelId = binding.channelId;
    auto healthy = streamBinding(3); healthy.channelId = {QStringLiteral("other")};
    if (coverageMode) {
        auto other = model.channels.first(); other.id = healthy.channelId; model.channels.append(other);
        for (const auto &input : {missing, healthy}) { auto definition = point; definition.id = input.pointId;
            model.points.append(definition); model.bindings.append(input); }
    }
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(
        preparePayload(encoded.value()), &prepared));
    const QString snapshotPath = directory.filePath(QStringLiteral("applied.json"));
    QVERIFY(Scada::ManagedConfigSnapshotStore(snapshotPath).save(prepared));
    Scada::ManagedConfigService service(5000, snapshotPath);
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    auto factory = std::make_shared<SimulatedFactory>();
    QVERIFY(service.restore(QStringLiteral("node-1"), factory));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, 5000);
    QCOMPARE(restored.first().first().toBool(), true);
    QCOMPARE(service.activeProjectId(), QStringLiteral("project-a"));
    const auto sourceGeneration = coverageMode ? service.runtime().channelManager()->statistics(binding.channelId).value().generation : 5;
    const PointStoreEvent initial = streamEvent(binding, 1, sourceGeneration, true);
    if (coverageMode != 2) {
    QVERIFY(service.runtime().pointStore()->update(initial.current,
                                                   initial.propagation));
    QTRY_COMPARE_WITH_TIMEOUT(service.pointSource()->latest().size(), 1, 5000);
    }

    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(
        directory.path(), QStringLiteral("localhost"), QStringLiteral("client")));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> serverSocket;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        serverSocket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    Scada::ManagedScadaTlsClient client;
    auto declaration = handshakeHello();
    declaration.capabilities.insert("capabilityNegotiationV1");declaration.capabilities.insert("controlContextV1");
    if (compact) declaration.capabilities.insert("pointSnapshotCompactV2");
    if (coverageMode) declaration.capabilities.unite({"pointDependencyIsolationV1", "pointDisplaySubsetV1"});
    declaration.appliedConfigRevision = QStringLiteral("revision-4");
    QVERIFY(client.connectToScada(
        QStringLiteral("127.0.0.1"), server.serverPort(),
        QStringLiteral("localhost"),
        testTlsConfiguration(directory.path(), QStringLiteral("client"),
                             QStringLiteral("localhost")),
        declaration, &service));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray buffer;
    QVERIFY(!takeTlsFrame(serverSocket, &buffer).isEmpty()); // Hello
    QJsonObject welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    QJsonArray projects = welcome.value(QStringLiteral("projects")).toArray();
    QJsonObject managedProject = projects.first().toObject();
    managedProject.insert(QStringLiteral("expectedConfigRevision"),
                          QStringLiteral("revision-4"));
    projects.replace(0, managedProject);
    welcome.insert(QStringLiteral("projects"), projects);
    welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","controlContextV1"};
    if (compact) { auto capabilities=welcome["negotiatedCapabilities"].toArray();capabilities.append("pointSnapshotCompactV2");welcome["negotiatedCapabilities"]=capabilities; }
    if (coverageMode) { auto capabilities=welcome["negotiatedCapabilities"].toArray();
        capabilities.append("pointDependencyIsolationV1");capabilities.append("pointDisplaySubsetV1");welcome["negotiatedCapabilities"]=capabilities; }
    serverSocket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    const QByteArray begin = takeTlsFrame(serverSocket, &buffer);
    const QByteArray chunk = takeTlsFrame(serverSocket, &buffer);
    const QByteArray cursor = takeTlsFrame(serverSocket, &buffer);
    const QByteArray end = takeTlsFrame(serverSocket, &buffer);
    QVERIFY(!begin.isEmpty() && !chunk.isEmpty() && !cursor.isEmpty() && !end.isEmpty());
    QVERIFY(!service.observationCaptureEnabled());
    QCOMPARE(QJsonDocument::fromJson(begin).object().value("schemaVersion").toInt(),coverageMode?3:compact?2:1);
    QCOMPARE(QJsonDocument::fromJson(cursor).object().value("sourceGenerations").toArray().size(),(coverageMode||compact)?0:1);
    QCOMPARE(QJsonDocument::fromJson(begin).object().value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("BeginPointSnapshot")));
    QCOMPARE(QJsonDocument::fromJson(chunk).object().value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PointSnapshotChunk")));
    QCOMPARE(QJsonDocument::fromJson(cursor).object().value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PointSnapshotCursor")));
    QCOMPARE(QJsonDocument::fromJson(end).object().value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("EndPointSnapshot")));
    QCOMPARE(QJsonDocument::fromJson(begin).object().value(QStringLiteral("nextSequence"))
                 .toString(), QStringLiteral("1"));
    const QString streamId = QJsonDocument::fromJson(begin).object().value(
        QStringLiteral("streamId")).toString();
    auto ack = [&](const QString &nextSequence) {
        return QJsonDocument(QJsonObject{
            {QStringLiteral("protocolVersion"), QStringLiteral("1")},
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("messageType"), QStringLiteral("DataAck")},
            {QStringLiteral("projectId"), QStringLiteral("project-a")},
            {QStringLiteral("nodeId"), QStringLiteral("node-1")},
            {QStringLiteral("instanceId"), declaration.instanceId},
            {QStringLiteral("configRevision"), QStringLiteral("revision-4")},
            {QStringLiteral("streamId"), streamId},
            {QStringLiteral("streamKind"), QStringLiteral("point")},
            {QStringLiteral("sessionEpoch"), QStringLiteral("7")},
            {QStringLiteral("nextSequence"), nextSequence},
            {QStringLiteral("level"), QStringLiteral("received")},
            {QStringLiteral("checkpointId"), QJsonValue(QJsonValue::Null)},
            {QStringLiteral("committedConsumers"), QJsonArray{}}})
            .toJson(QJsonDocument::Compact);
    };
    if (coverageMode) {
        namespace R = powercommscada::integration::forward_;
        namespace RT = powercommscada::realtime;
        QHash<QString,R::TrustedSnapshotBinding> trusted;
        for (const auto &input : {binding,missing,healthy}) trusted.insert(input.pointId.value,
            {input.id.value,input.channelId.value,"iec104","singlePoint",1});
        R::ForwardHello greeting;greeting.nodeId="node-1";greeting.instanceId=declaration.instanceId;
        greeting.machineIdentityId="machine-1";greeting.mode=R::ForwardMode::Managed;
        greeting.appliedConfigRevision="revision-4";greeting.maxBatchBytes=4096;
        greeting.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","pointDependencyIsolationV1"};
        greeting.supportedValueKinds={"singlePoint"};greeting.sourceProtocols={"iec104"};
        R::ForwardSessionGuard authority;
        QVERIFY(authority.open(greeting,u"machine-1",R::RegisteredForwardNode{"node-1","machine-1",true,true,{"project-a"}},
            {"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project-a","revision-4"}},7,{"pointDependencyIsolationV1"}));
        R::PointStreamReceiver receiver(trusted);QString error;
        QCOMPARE(receiver.receive(begin,authority,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(receiver.receive(chunk,authority,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(receiver.receive(cursor,authority,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
        QVERIFY2(receiver.receive(end,authority,&error)==R::PointStreamReceiver::Outcome::SnapshotInstalled,qPrintable(error));
        QCOMPARE(receiver.readView().coveredPointCount(),3);
        QCOMPARE(receiver.readView().pointCount(),coverageMode==2?0:1);
        QVERIFY(!receiver.readView().evidence(missing.pointId.value)->observation);
        QSignalSpy disconnected(&client,&Scada::ManagedScadaTlsClient::disconnected);
        serverSocket->write(tlsFrame(ack("1")));
        auto update = [&](const PointBinding &input, bool value) {
            const auto generation=service.runtime().channelManager()->statistics(input.channelId).value().generation;
            const auto event=streamEvent(input,service.runtime().pointStore()->sequence()+1,generation,value);
            QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));
        };
        // Each frame is accepted through the actual SCADA decoder; only then
        // acknowledge its memory watermark to release the next sender frame.
        auto accept = [&]() -> RT::PointEvidenceBatch {
            const auto raw=takeTlsFrame(serverSocket,&buffer);RT::PointEvidenceBatch evidence;
            const auto outcome=receiver.receive(raw,authority,&error,nullptr,&evidence);
            if(outcome!=R::PointStreamReceiver::Outcome::EvidenceApplied) {
                QTest::qFail(qPrintable(QStringLiteral("coverage frame rejected: ")+error+QString::fromUtf8(raw)),__FILE__,__LINE__);return {};
            }
            serverSocket->write(tlsFrame(ack(QString::number(receiver.readView().nextSequence()))));
            return evidence;
        };
        update(healthy,true);auto firstHealthy=accept();QCOMPARE(firstHealthy.changes.size(),1);
        QCOMPARE(firstHealthy.changes[0].kind,RT::PointEvidenceKind::Baseline);
        update(missing,true);auto firstMissing=accept();QCOMPARE(firstMissing.changes.size(),1);
        QCOMPARE(firstMissing.changes[0].kind,RT::PointEvidenceKind::Baseline);
        QVERIFY(receiver.readView().evidence(missing.pointId.value)->available());
        factory->endpoints.value("input")->setChannelState(ChannelState::Disconnected);
        auto lost=accept();QCOMPARE(lost.changes.size(),1);QCOMPARE(lost.changes[0].kind,RT::PointEvidenceKind::ChannelUnavailable);
        QVERIFY(!receiver.readView().evidence(missing.pointId.value)->available());
        QVERIFY(receiver.readView().evidence(healthy.pointId.value)->available());
        QTRY_COMPARE(service.pointSource()->lastStoreSequence(),service.runtime().pointStore()->sequence());
        update(healthy,false);auto unaffected=accept();QCOMPARE(unaffected.changes.size(),1);
        QCOMPARE(unaffected.changes[0].kind,RT::PointEvidenceKind::Observation);
        factory->endpoints.value("input")->setChannelState(ChannelState::Running);
        update(missing,false);auto restoredValue=accept();QCOMPARE(restoredValue.changes.size(),1);
        QCOMPARE(restoredValue.changes[0].kind,RT::PointEvidenceKind::Baseline);
        // Queue an ordinary value, a rapid loss/recovery and a recovery value
        // before the Store notification turn. The lifecycle cursor must keep
        // all three meanings in order; it must not turn local invalidation
        // metadata into a bad-quality observation or forget the short loss.
        update(missing,true);
        factory->endpoints.value("input")->setChannelState(ChannelState::Disconnected);
        QCoreApplication::sendPostedEvents(service.runtime().channelManager(), QEvent::MetaCall);
        factory->endpoints.value("input")->setChannelState(ChannelState::Running);
        QCoreApplication::sendPostedEvents(service.runtime().channelManager(), QEvent::MetaCall);
        update(missing,false);
        QVector<RT::PointEvidenceKind> kinds;
        for (int frame=0;frame<3 && kinds.size()<3;++frame) {
            const auto evidence=accept();
            for (const auto &change:evidence.changes) kinds.append(change.kind);
        }
        QCOMPARE(kinds,(QVector<RT::PointEvidenceKind>{RT::PointEvidenceKind::Observation,
            RT::PointEvidenceKind::ChannelUnavailable,RT::PointEvidenceKind::Baseline}));
        const auto healthyGeneration=service.runtime().channelManager()->statistics(healthy.channelId).value().generation;
        const auto bad=streamEvent(healthy,service.runtime().pointStore()->sequence()+1,healthyGeneration,true);
        auto realBad=bad;realBad.current.quality.validity=Validity::Bad;
        realBad.current.quality.protocolRawCode=QByteArray(1,char(0x80));
        QVERIFY(service.runtime().pointStore()->update(realBad.current,realBad.propagation));
        auto badEvidence=accept();QCOMPARE(badEvidence.changes.size(),1);
        QCOMPARE(badEvidence.changes[0].kind,RT::PointEvidenceKind::Observation);
        QCOMPARE(receiver.readView().evidence(healthy.pointId.value)->observation->quality.validity,RT::Validity::Bad);
        QVERIFY(receiver.readView().evidence(healthy.pointId.value)->available());
        const auto oldGeneration=service.runtime().channelManager()->statistics(missing.channelId).value().generation;
        factory->endpoints.value("input")->setChannelState(ChannelState::Disconnected);
        auto retired=accept();QCOMPARE(retired.changes.size(),1);
        QCOMPARE(retired.changes[0].kind,RT::PointEvidenceKind::ChannelUnavailable);
        factory->endpoints.value("input")->setChannelState(ChannelState::Connecting);
        QCoreApplication::sendPostedEvents(service.runtime().channelManager(),QEvent::MetaCall);
        auto reconnecting=accept();QCOMPARE(reconnecting.changes.size(),1);
        QCOMPARE(reconnecting.changes[0].kind,RT::PointEvidenceKind::ChannelUnavailable);
        const auto newGeneration=service.runtime().channelManager()->statistics(missing.channelId).value().generation;
        QVERIFY(newGeneration>oldGeneration);
        factory->endpoints.value("input")->setChannelState(ChannelState::Running);
        QCoreApplication::sendPostedEvents(service.runtime().channelManager(),QEvent::MetaCall);
        // A late event carrying the retired source generation advances only
        // the local Store cursor; it cannot create a recovery baseline.
        const auto late=streamEvent(missing,service.runtime().pointStore()->sequence()+1,oldGeneration,true);
        QVERIFY(service.runtime().pointStore()->update(late.current,late.propagation));
        QTRY_COMPARE(service.pointSource()->lastStoreSequence(),service.runtime().pointStore()->sequence());
        QTest::qWait(30);QCOMPARE(serverSocket->bytesAvailable(),qint64(0));QVERIFY(buffer.isEmpty());
        QVERIFY(!receiver.readView().evidence(missing.pointId.value)->available());
        update(missing,false);auto newBaseline=accept();QCOMPARE(newBaseline.changes.size(),1);
        QCOMPARE(newBaseline.changes[0].kind,RT::PointEvidenceKind::Baseline);
        QCOMPARE(newBaseline.changes[0].observation->sourceGeneration,newGeneration);
        update(healthy,false);auto continuous=accept();QCOMPARE(continuous.changes.size(),1);
        QCOMPARE(continuous.changes[0].kind,RT::PointEvidenceKind::Observation);
        QCOMPARE(continuous.changes[0].observation->sourceGeneration,healthyGeneration);
        QCOMPARE(receiver.readView().identity().streamId,streamId);
        QCOMPARE(receiver.readView().sessionEpoch(),quint64(7));QCOMPARE(disconnected.size(),0);
        // A generation not vouched for by the local channel owner has no
        // provable range. It must still close the whole authenticated stream.
        if(coverageMode==1){
            const auto unproven=streamEvent(missing,service.runtime().pointStore()->sequence()+1,newGeneration+1,true);
            QVERIFY(service.runtime().pointStore()->update(unproven.current,unproven.propagation));
        }else{
            // This callback reports loss before Store assignment; waiting for
            // a subsequent Store sequence gap would leave the stream trusted.
            emit service.runtime().runtimeError({AppErrorCode::QueueFull,"isolated shared queue failure",{}, {}});
        }
        QTRY_COMPARE(disconnected.size(),1);
        QCOMPARE(serverSocket->bytesAvailable(),qint64(0));
        client.disconnectFromScada();return;
    }
    const PointStoreEvent changed = streamEvent(binding, 2, 5, false);
    QVERIFY(service.runtime().pointStore()->update(changed.current,
                                                   changed.propagation));
    QTest::qWait(100);
    QCOMPARE(serverSocket->bytesAvailable(), qint64{0});
    serverSocket->write(tlsFrame(ack(QStringLiteral("1"))));
    QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 5000);
    const QByteArray batch = takeTlsFrame(serverSocket, &buffer);
    QVERIFY(!batch.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(batch).object().value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PointUpdateBatch")));
    QCOMPARE(QJsonDocument::fromJson(batch).object().value(
        QStringLiteral("updates")).toArray().first().toObject().value(
        QStringLiteral("sequence")).toString(), QStringLiteral("1"));
    const PointStoreEvent secondChange = streamEvent(binding, 3, 5, true);
    QVERIFY(service.runtime().pointStore()->update(secondChange.current,
                                                   secondChange.propagation));
    QTest::qWait(100);
    QCOMPARE(serverSocket->bytesAvailable(), qint64{0});
    serverSocket->write(tlsFrame(ack(QStringLiteral("2"))));
    QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 5000);
    const QByteArray secondBatch = takeTlsFrame(serverSocket, &buffer);
    QCOMPARE(QJsonDocument::fromJson(secondBatch).object().value(
        QStringLiteral("updates")).toArray().first().toObject().value(
        QStringLiteral("sequence")).toString(), QStringLiteral("2"));
    QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"projectId","project-a"},{"nodeId","node-1"},{"instanceId",declaration.instanceId},{"sessionEpoch","7"},{"configRevision","revision-4"},
        {"channelId","input"},{"pointId","point-1"},{"bindingId","binding-1"},{"sourceGeneration","5"},{"commonAddress",1}};
    const auto generation=service.runtime().channelManager()->statistics({"input"}).value().generation;QVERIFY(generation);QVERIFY(generation!=5);
    for(int mode=0;mode<5;++mode){auto q=query;q["requestId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if(mode==1)q["commonAddress"]=2;if(mode==2)q["sourceGeneration"]="6";if(mode==3)q["bindingId"]="other";if(mode==4)q["configRevision"]="other";
        serverSocket->write(tlsFrame(QJsonDocument(q).toJson(QJsonDocument::Compact)));
        const auto reply=QJsonDocument::fromJson(takeTlsFrame(serverSocket,&buffer)).object();
        QVERIFY(PowerComm::ControlWire::matchesContextResult(reply,q));QCOMPARE(reply["available"].toBool(),mode==0);
        QCOMPARE(reply["channelGeneration"].toString(),mode==0?QString::number(generation):QStringLiteral("0"));
    }
    serverSocket->write(tlsFrame(ack(QStringLiteral("4"))));
    QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 5000);

    serverSocket = nullptr;
    buffer.clear();
    Scada::ManagedScadaTlsClient stalledClient(nullptr, 300);
    QVERIFY(stalledClient.connectToScada(
        QStringLiteral("127.0.0.1"), server.serverPort(),
        QStringLiteral("localhost"),
        testTlsConfiguration(directory.path(), QStringLiteral("client"),
                             QStringLiteral("localhost")),
        declaration, &service));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QVERIFY(!takeTlsFrame(serverSocket, &buffer).isEmpty()); // Hello
    serverSocket->write(tlsFrame(QJsonDocument(welcome).toJson(
        QJsonDocument::Compact)));
    for (int i = 0; i < 4; ++i)
        QVERIFY(!takeTlsFrame(serverSocket, &buffer).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(stalledClient.isReady(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!stalledClient.isReady(), 3000);
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::managedTlsCompactSnapshotSingleSource5000()
{
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("client")));
    auto model=project();
    constexpr int count=5000;
    for(int i=1;i<=count;++i){auto binding=streamBinding(i);binding.channelId={QStringLiteral("input")};
        PointDefinition point;point.id=binding.pointId;point.name=point.id.value;point.kind=PointKind::Status;point.valueType=ValueType::Boolean;
        model.points.append(point);model.bindings.append(binding);}
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);
    Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));
    const QString snapshotPath=directory.filePath(QStringLiteral("applied.json"));
    QVERIFY(Scada::ManagedConfigSnapshotStore(snapshotPath).save(prepared));
    Scada::ManagedConfigService service(30000,snapshotPath);QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);
    QVERIFY(service.restore(QStringLiteral("node-1"),std::make_shared<SimulatedFactory>()));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,30000);QVERIFY(restored.first().first().toBool());
    for(int i=1;i<=count;++i){auto binding=streamBinding(i);binding.channelId={QStringLiteral("input")};
        auto event=streamEvent(binding,quint64(i),5,i%2==0);QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));
        if(i%200==0)QCoreApplication::processEvents();}
    QTRY_COMPARE_WITH_TIMEOUT(service.pointSource()->latest().size(),count,30000);
    QSslServer server;server.setSslConfiguration(testTlsConfiguration(directory.path(),QStringLiteral("localhost"),QStringLiteral("client")));
    QVERIFY(server.listen(QHostAddress::LocalHost,0));QPointer<QSslSocket> socket;
    QObject::connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket *>(server.nextPendingConnection());});
    Scada::ManagedScadaTlsClient client(nullptr,30000);auto hello=handshakeHello();hello.capabilities.insert("capabilityNegotiationV1");
    hello.capabilities.insert("pointSnapshotCompactV2");hello.appliedConfigRevision=QStringLiteral("revision-4");hello.maxBatchBytes=65536;
    QVERIFY(client.connectToScada(QStringLiteral("127.0.0.1"),server.serverPort(),QStringLiteral("localhost"),
        testTlsConfiguration(directory.path(),QStringLiteral("client"),QStringLiteral("localhost")),hello,&service));
    QTRY_VERIFY_WITH_TIMEOUT(socket,5000);QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
    auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();welcome["maxBatchBytes"]=65536;
    auto projects=welcome["projects"].toArray();auto first=projects.first().toObject();first["expectedConfigRevision"]="revision-4";projects.replace(0,first);welcome["projects"]=projects;
    welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","pointSnapshotCompactV2"};socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    const auto begin=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QCOMPARE(begin["schemaVersion"].toInt(),2);QCOMPARE(begin["pointCount"].toInt(),count);
    QSet<QString> seen;const int chunks=begin["chunkCount"].toInt();QVERIFY(chunks>1);
    for(int i=0;i<chunks;++i){const auto chunk=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
        QCOMPARE(chunk["schemaVersion"].toInt(),2);QCOMPARE(chunk["chunkIndex"].toInt(),i);
        for(const auto &value:chunk["points"].toArray()){const auto p=value.toObject();const auto id=p["pointId"].toString();QVERIFY(!seen.contains(id));seen.insert(id);}}
    QCOMPARE(seen.size(),count);QVERIFY(seen.contains("point-5000"));
    const auto cursor=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QCOMPARE(cursor["schemaVersion"].toInt(),2);QVERIFY(cursor["sourceGenerations"].toArray().isEmpty());
    const auto end=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QCOMPARE(end["pointCount"].toInt(),count);
    const QJsonObject ack{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DataAck"},{"projectId","project-a"},{"nodeId","node-1"},
        {"instanceId",hello.instanceId},{"configRevision","revision-4"},{"streamId",begin["streamId"]},{"streamKind","point"},
        {"sessionEpoch","7"},{"nextSequence","1"},{"level","received"},{"checkpointId",QJsonValue(QJsonValue::Null)},{"committedConsumers",QJsonArray{}}};
    socket->write(tlsFrame(QJsonDocument(ack).toJson(QJsonDocument::Compact)));
    auto binding=streamBinding(count);binding.channelId={QStringLiteral("input")};auto changed=streamEvent(binding,count+1,5,false);
    QVERIFY(service.runtime().pointStore()->update(changed.current,changed.propagation));
    const auto batch=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QCOMPARE(batch["messageType"].toString(),QStringLiteral("PointUpdateBatch"));
    QCOMPARE(batch["updates"].toArray().first().toObject()["pointId"].toString(),QStringLiteral("point-5000"));
    client.disconnectFromScada();QVERIFY(service.runtime().stop());
}

void RuntimeTests::recoveryDisplayDuringRawReplay_data()
{
    QTest::addColumn<bool>("compact");
    QTest::addColumn<QString>("scenario");
    QTest::newRow("full-display-and-acknowledged-handoff") << false << QString("stale-ack");
    QTest::newRow("compact-display-and-acknowledged-handoff") << true << QString("stale-ack");
    QTest::newRow("input-loss-closes-display") << true << QString("display-loss");
    QTest::newRow("preview-ack-anchor-first") << false << QString("anchor-first");
    QTest::newRow("preview-ack-boundary-first") << true << QString("boundary-first");
    QTest::newRow("preview-not-negotiated") << true << QString("fallback");
    QTest::newRow("preview-cannot-be-acknowledged") << false << QString("premature-ack");
    QTest::newRow("preview-wrong-boundary") << true << QString("wrong-boundary");
    QTest::newRow("input-loss-closes-preview") << true << QString("preview-loss");
    for (const auto name : {"defer-direct", "defer-duplicate", "defer-wrong", "defer-loss",
                            "defer-snapshot", "defer-fallback", "defer-timeout"})
        QTest::newRow(name) << true << QString::fromLatin1(name);
}

void RuntimeTests::recoveryDisplayDuringRawReplay()
{
    namespace R = PowerComm::ForwardWire::Recovery;
    QFETCH(bool, compact);
    QFETCH(QString, scenario);
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(makeTestCertificate(directory.path(), "localhost"));
    QVERIFY(makeTestCertificate(directory.path(), "client"));
    PowerCommForwarder::DurableEventQueue events;
    PowerCommForwarder::DurableObservationQueue observations;
    QVERIFY(events.open(directory.filePath("events.db")));
    observations.open(directory.filePath("observations.db"));
    QTRY_VERIFY(events.status()["ready"].toBool() && observations.status()["ready"].toBool());
    const auto model = projectWithDerivedOutput();
    const auto binding = model.bindings.first();
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()), &prepared));
    const auto path = directory.filePath("applied.json");
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    Scada::ManagedConfigService service(5000, path);
    service.setEventQueue(&events);
    service.setObservationQueue(&observations);
    const auto factory = std::make_shared<SimulatedFactory>();
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    QVERIFY(service.restore(u"node-1", factory));
    QTRY_COMPARE(restored.size(), 1);
    QVERIFY(restored.first().first().toBool());
    const auto generation = service.runtime().channelManager()->statistics(binding.channelId).value().generation;
    auto observe = [&](bool value) {
        auto *store = service.runtime().pointStore();
        const auto event = streamEvent(binding, store->sequence() + 1, generation, value);
        return bool(store->update(event.current, event.propagation));
    };
    const bool direct = scenario == "defer-direct";
    if (!direct) {
        QVERIFY(observe(false));
        QTRY_VERIFY(service.pointSource()->hasCurrentInputGenerations());
        QTRY_COMPARE(observations.status()["nextSequence"], QJsonValue("3"));
    }

    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(directory.path(), "localhost", "client"));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> socket;
    connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        socket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    auto hello = handshakeHello();
    hello.appliedConfigRevision = "revision-4";
    hello.maxBatchBytes = 64 * 1024;
    hello.supportedValueKinds.insert("singlePoint");
    QJsonArray caps{"alarmRecoveryAnchorV1", "capabilityNegotiationV1", "recoveryObservationBoundariesV1",
                    "recoveryObservationTransportV2", "recoveryObservationsV1", "recoveryPointDisplayV1"};
    if (compact) caps.insert(2, "pointSnapshotCompactV2");
    const bool preview = scenario != "fallback" && scenario != "stale-ack" && scenario != "display-loss";
    if (preview) caps.append("recoveryPointPreviewV1");
    const bool online = scenario.startsWith("defer-") || scenario == "anchor-first";
    if (online && scenario != "defer-fallback") caps.insert(2, "pointAckPreviewV1");
    if (scenario == "defer-fallback") hello.capabilities.insert("pointAckPreviewV1");
    if (scenario == "fallback") hello.capabilities.insert("recoveryPointPreviewV1");
    for (const auto &cap : caps) hello.capabilities.insert(cap.toString());
    auto welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    welcome["negotiatedCapabilities"] = caps;
    welcome["maxBatchBytes"] = hello.maxBatchBytes;
    auto project = welcome["projects"].toArray().first().toObject();
    project["expectedConfigRevision"] = hello.appliedConfigRevision;
    welcome["projects"] = QJsonArray{project};
    Scada::ManagedScadaTlsClient client(nullptr, scenario == "defer-timeout" ? 2000 : 10000);
    QVERIFY(client.connectToScada("127.0.0.1", server.serverPort(), "localhost",
        testTlsConfiguration(directory.path(), "client", "localhost"), hello, &service));
    QTRY_VERIFY(socket);
    QByteArray buffer;
    auto read = [&] { return QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object(); };
    auto write = [&](const QJsonObject &frame) { socket->write(tlsFrame(R::encode(frame))); };
    QCOMPARE(read()["messageType"], QJsonValue("ForwardHello"));
    write(welcome);

    // Withhold all durable ACKs, including for the active capture. The
    // complete display and an actual input change still have to arrive.
    QList<QJsonObject> raw;
    auto readDisplay = [&] {
        auto message = read();
        while (message["messageType"] == QJsonValue("RecoveryObservationBatch")) {
            raw.append(message);
            message = read();
        }
        return message;
    };
    QJsonObject pointAck{{"protocolVersion", "1"}, {"schemaVersion", 1}, {"messageType", "DataAck"},
        {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", hello.instanceId},
        {"configRevision", hello.appliedConfigRevision}, {"streamId", ""},
        {"streamKind", "point"}, {"sessionEpoch", "7"}, {"nextSequence", "1"},
        {"level", "received"}, {"checkpointId", QJsonValue::Null}, {"committedConsumers", QJsonArray{}}};
    const auto deferred = [&](int next) {
        auto notice = pointAck;
        for (const auto key : {"level", "streamKind", "checkpointId", "committedConsumers"})
            notice.remove(key);
        notice["messageType"] = "PointAckDeferred";
        notice["nextSequence"] = QString::number(next);
        return notice;
    };
    QJsonObject display;
    if (direct) {
        // Drain the capture marker before the very first physical input.
        // This session reaches business delivery without any display handoff.
        const auto marker = read();
        QVERIFY(R::batch(marker));
        QCOMPARE(marker["records"].toArray().size(), 1);
        // A gap marker never contributes to retainedCount. Wait for its
        // actual TLS receipt and keep the next raw read from racing the
        // first snapshot. Sending the snapshot resumes raw transport.
        auto *sender = client.findChild<Scada::ManagedObservationSender *>();
        QVERIFY(sender);
        sender->pauseTransport(true);
        write(R::receipt(marker, QStringLiteral("receipt-2"), 2));
        QTRY_COMPARE(sender->stats()["acknowledgedFrames"], QJsonValue("1"));
        QVERIFY(observe(true));
        QTRY_VERIFY(service.pointSource()->hasCurrentInputGenerations());
    } else {
        display = readDisplay();
        QCOMPARE(display["messageType"], QJsonValue("BeginPointSnapshot"));
        QCOMPARE(display["schemaVersion"], QJsonValue(compact ? 2 : 1));
        QCOMPARE(display["recoveryDisplayOnly"], QJsonValue(true));
        QCOMPARE(display["pointCount"], QJsonValue(1));
        for (const auto type : {"PointSnapshotChunk", "PointSnapshotCursor", "EndPointSnapshot"}) {
            const auto frame = readDisplay();
            QCOMPARE(frame["messageType"], QJsonValue(type));
            QCOMPARE(frame["streamId"], display["streamId"]);
            QVERIFY(!frame.contains("recoveryDisplayOnly"));
        }
        pointAck["streamId"] = display["streamId"];
        write(pointAck);
        QVERIFY(observe(true));
        const auto update = readDisplay();
        QCOMPARE(update["messageType"], QJsonValue("PointUpdateBatch"));
        QCOMPARE(update["streamId"], display["streamId"]);
        const auto value = update["updates"].toArray().first().toObject();
        QCOMPARE(value["sequence"], QJsonValue("1"));
        QCOMPARE(value["value"].toObject()["value"], QJsonValue(true));
        if (scenario == "display-loss") {
            factory->endpoints.value("input")->setChannelState(ChannelState::Disconnected);
            QTRY_VERIFY(!client.isReady());
            QVERIFY(service.runtime().stop());
            return;
        }

        // Drain raw while withholding the display increment ACK. The new
        // business snapshot cannot be interleaved with outstanding display data.
        quint64 next = 1;
        while (next < 4) {
            const auto frame = raw.isEmpty() ? read() : raw.takeFirst();
            QVERIFY(R::batch(frame));
            const auto records = frame["records"].toArray();
            QCOMPARE(records.first().toObject()["sequence"], QJsonValue(QString::number(next)));
            next = records.last().toObject()["sequence"].toString().toULongLong() + 1;
            write(R::receipt(frame, QStringLiteral("receipt-%1").arg(next), next));
        }
        QTRY_COMPARE(observations.status()["retainedCount"].toInteger(), 0);
        QTest::qWait(50);
        QVERIFY(buffer.isEmpty() && socket->bytesAvailable() == 0);
        pointAck["nextSequence"] = "2";
        write(pointAck);
    }
    const auto fresh = readDisplay();
    QCOMPARE(fresh["messageType"], QJsonValue("BeginPointSnapshot"));
    QVERIFY(!fresh.contains("recoveryDisplayOnly"));
    QVERIFY(fresh["streamId"] != display["streamId"] && fresh["snapshotId"] != display["snapshotId"]);
    const auto chunk = readDisplay();
    QCOMPARE(chunk["points"].toArray().first().toObject()["value"].toObject()["value"], QJsonValue(true));
    QCOMPARE(read()["messageType"], QJsonValue("PointSnapshotCursor"));
    const auto end = read();
    QCOMPARE(end["messageType"], QJsonValue("EndPointSnapshot"));
    const auto anchor = read();
    const auto boundary = read();
    QCOMPARE(anchor["messageType"], QJsonValue("AlarmRecoveryAnchor"));
    QCOMPARE(boundary["messageType"], QJsonValue("RecoveryObservationBoundary"));
    for (const auto &message : {anchor, boundary}) {
        QCOMPARE(message["pointStreamId"], fresh["streamId"]);
        QCOMPARE(message["snapshotId"], fresh["snapshotId"]);
        QCOMPARE(message["snapshotChunksSha256"], end["chunksSha256"]);
    }
    QCOMPARE(boundary["anchorId"], anchor["anchorId"]);
    QCOMPARE(boundary["cursor"].toObject()["context"].toObject()["captureId"], QJsonValue(service.captureId()));
    if (scenario == "stale-ack") {
        // The old display ACK must never release the new business stream.
        write(pointAck);
        QTRY_VERIFY(!client.isReady());
        QVERIFY(service.runtime().stop());
        return;
    }

    pointAck["streamId"] = fresh["streamId"];
    pointAck["nextSequence"] = "1";
    if (scenario == "defer-snapshot") {
        write(deferred(1));
        QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 1500);
        QVERIFY(service.runtime().stop());
        return;
    }

    QJsonObject anchorAck{{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "AlarmRecoveryAnchorAck"}, {"anchorId", anchor["anchorId"]},
        {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", hello.instanceId},
        {"configRevision", hello.appliedConfigRevision}, {"sessionEpoch", "7"}, {"status", "locallyPersisted"}};
    auto boundaryAck = boundary;
    for (const auto key : {"pointStreamId", "snapshotId", "snapshotChunksSha256", "cursor"})
        boundaryAck.remove(key);
    boundaryAck["messageType"] = "RecoveryObservationBoundaryAck";
    boundaryAck["status"] = "locallyPersisted";
    QCOMPARE(boundaryAck.size(), 11);

    const auto exerciseDeferred = [&](int next) {
        write(deferred(scenario == "defer-wrong" ? next + 1 : next));
        if (scenario == "defer-duplicate") write(deferred(next));
        if (scenario == "defer-wrong" || scenario == "defer-duplicate" || scenario == "defer-fallback") {
            QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 1500);
            return;
        }
        auto expectPreview = [&](int sequence, bool value, QJsonObject *formal) {
            *formal = readDisplay();
            QCOMPARE(formal->value("messageType"), QJsonValue("PointPreviewBatch"));
            QCOMPARE(formal->value("streamId"), fresh["streamId"]);
            const auto updates = formal->value("updates").toArray();
            QCOMPARE(updates.size(), 1);
            const auto update = updates.first().toObject();
            QCOMPARE(update["sequence"], QJsonValue(QString::number(sequence)));
            QCOMPARE(update["value"].toObject()["value"], QJsonValue(value));
            (*formal)["messageType"] = "PointUpdateBatch";
        };
        QJsonObject first, second;
        QVERIFY(observe(true));
        expectPreview(next, true, &first);
        if (scenario == "defer-loss" || scenario == "defer-timeout") {
            if (scenario == "defer-loss")
                factory->endpoints.value("input")->setChannelState(ChannelState::Disconnected);
            // A notice must not acknowledge the outstanding business batch.
            QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 3500);
            buffer += socket->readAll();
            QVERIFY(!buffer.contains("PointUpdateBatch"));
            return;
        }
        QVERIFY(observe(false));
        expectPreview(next + 1, false, &second);
        // The real ACK advances one batch at a time, preserving exact preview boundaries.
        pointAck["nextSequence"] = QString::number(next);
        write(pointAck);
        QCOMPARE(readDisplay(), first);
        pointAck["nextSequence"] = QString::number(next + 1);
        write(pointAck);
        QCOMPARE(readDisplay(), second);
        // A later outstanding business batch can open a new preview window.
        write(deferred(next + 2));
        QVERIFY(observe(true));
        QJsonObject third;
        expectPreview(next + 2, true, &third);
        pointAck["nextSequence"] = QString::number(next + 2);
        write(pointAck);
        QCOMPARE(readDisplay(), third);
        QVERIFY(client.isReady());
    };
    if (direct) {
        write(pointAck);
        write(anchorAck);
        write(boundaryAck);
        QVERIFY(observe(false));
        const auto live = readDisplay();
        QCOMPARE(live["messageType"], QJsonValue("PointUpdateBatch"));
        QCOMPARE(live["updates"].toArray().first().toObject()["sequence"], QJsonValue("1"));
        exerciseDeferred(2);
        client.disconnectFromScada();
        QVERIFY(service.runtime().stop());
        return;
    }

    // The point ACK opens the preview window, but the two durable fences
    // still guard business delivery. New raw observations continue in parallel.
    QVERIFY(observe(false));
    const auto firstRaw = read();
    QVERIFY(R::batch(firstRaw));
    QCOMPARE(firstRaw["records"].toArray().first().toObject()["sequence"], QJsonValue("4"));
    QTest::qWait(150);
    QVERIFY(buffer.isEmpty() && socket->bytesAvailable() == 0);
    write(pointAck);
    QList<QJsonObject> expected;
    if (preview) {
        auto firstPreview = read();
        QCOMPARE(firstPreview["messageType"], QJsonValue("PointPreviewBatch"));
        QCOMPARE(firstPreview["streamId"], fresh["streamId"]);
        const auto updates = firstPreview["updates"].toArray();
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().toObject()["sequence"], QJsonValue("1"));
        QCOMPARE(updates.first().toObject()["value"].toObject()["value"], QJsonValue(false));
        firstPreview["messageType"] = "PointUpdateBatch";
        expected.append(firstPreview);
    } else {
        QTest::qWait(180);
        QVERIFY(buffer.isEmpty() && socket->bytesAvailable() == 0);
    }
    QTRY_COMPARE(observations.status()["retainedCount"].toInteger(), 1);
    if (scenario == "premature-ack") {
        pointAck["nextSequence"] = "2";
        write(pointAck);
        QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 1500);
        QVERIFY(service.runtime().stop());
        return;
    }
    const bool boundaryFirst = scenario == "boundary-first";
    write(boundaryFirst ? boundaryAck : anchorAck);
    QVERIFY(observe(true));
    if (preview) {
        auto secondPreview = readDisplay();
        QCOMPARE(secondPreview["messageType"], QJsonValue("PointPreviewBatch"));
        QCOMPARE(secondPreview["streamId"], fresh["streamId"]);
        const auto updates = secondPreview["updates"].toArray();
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().toObject()["sequence"], QJsonValue("2"));
        QCOMPARE(updates.first().toObject()["value"].toObject()["value"], QJsonValue(true));
        secondPreview["messageType"] = "PointUpdateBatch";
        expected.append(secondPreview);
    }
    const auto secondRaw = raw.isEmpty() ? read() : raw.takeFirst();
    QVERIFY(R::batch(secondRaw));
    QCOMPARE(secondRaw["records"].toArray().first().toObject()["sequence"], QJsonValue("5"));
    QTest::qWait(150);
    QVERIFY(client.isReady());
    QVERIFY(buffer.isEmpty() && socket->bytesAvailable() == 0);
    if (scenario == "preview-loss" || scenario == "wrong-boundary") {
        if (scenario == "preview-loss")
            factory->endpoints.value("input")->setChannelState(ChannelState::Disconnected);
        else {
            boundaryAck["boundaryId"] = "another-boundary";
            write(boundaryAck);
        }
        QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 1500);
        buffer += socket->readAll();
        QVERIFY(!buffer.contains("PointUpdateBatch"));
        QVERIFY(service.runtime().stop());
        return;
    }
    write(boundaryFirst ? anchorAck : boundaryAck);
    if (preview) {
        // Both updates fit one frame, but their preview grouping is binding.
        QCOMPARE(read(), expected.first());
        QTest::qWait(100);
        QVERIFY(buffer.isEmpty() && socket->bytesAvailable() == 0);
        pointAck["nextSequence"] = "2";
        write(pointAck);
        QCOMPARE(read(), expected.last());
    } else {
        const auto batch = read();
        QCOMPARE(batch["messageType"], QJsonValue("PointUpdateBatch"));
        QCOMPARE(batch["streamId"], fresh["streamId"]);
        const auto updates = batch["updates"].toArray();
        QCOMPARE(updates.size(), 2);
        QCOMPARE(updates.first().toObject()["sequence"], QJsonValue("1"));
        QCOMPARE(updates.last().toObject()["sequence"], QJsonValue("2"));
    }
    pointAck["nextSequence"] = "3";
    write(pointAck);
    QCOMPARE(observations.status()["retainedCount"].toInteger(), 2);
    write(R::receipt(secondRaw, QStringLiteral("receipt-6"), 6));
    QTRY_COMPARE(observations.status()["retainedCount"].toInteger(), 0);
    QVERIFY(observe(false));
    const auto live = readDisplay();
    QCOMPARE(live["messageType"], QJsonValue("PointUpdateBatch"));
    QCOMPARE(live["updates"].toArray().first().toObject()["sequence"], QJsonValue("3"));
    QVERIFY(client.isReady());
    if (online) exerciseDeferred(4);
    client.disconnectFromScada();
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::managedTlsAlarmAnchorFencesSnapshotAndRequiresExactReceipt_data()
{
    QTest::addColumn<bool>("compact");
    QTest::addColumn<int>("coverageMode");
    QTest::newRow("legacy") << false << 0;
    QTest::newRow("compact") << true << 0;
    QTest::newRow("coverage-anchor") << false << 1;
    QTest::newRow("coverage-wrong-catalog-ack") << false << 2;
    QTest::newRow("coverage-old-ack-rejected") << false << 3;
}

void RuntimeTests::managedTlsAlarmAnchorFencesSnapshotAndRequiresExactReceipt()
{
    QFETCH(bool, compact);
    QFETCH(int, coverageMode);
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(makeTestCertificate(directory.path(), "localhost"));
    QVERIFY(makeTestCertificate(directory.path(), "client"));
    PowerCommForwarder::DurableEventQueue queue;
    QSignalSpy ready(&queue, &PowerCommForwarder::DurableEventQueue::ready);
    QVERIFY(queue.open(directory.filePath("events.db")));
    QTRY_COMPARE(ready.size(), 1); QVERIFY(ready.first().first().toBool());
    ProjectModel model = projectWithDerivedOutput();
    const PointBinding binding = model.bindings.first();
    auto missing=streamBinding(2);missing.channelId=binding.channelId;
    if(coverageMode){auto point=model.points.first();point.id=missing.pointId;model.points.append(point);model.bindings.append(missing);}
    const auto encoded = ProjectModelJsonCodec::encode(model); QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()), &prepared));
    const QString path = directory.filePath("applied.json");
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    Scada::ManagedConfigService service(5000, path); service.setEventQueue(&queue);
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    QVERIFY(service.restore(QStringLiteral("node-1"), std::make_shared<SimulatedFactory>()));
    QTRY_COMPARE(restored.size(), 1); QVERIFY(restored.first().first().toBool());
    const auto generation=coverageMode?service.runtime().channelManager()->statistics(binding.channelId).value().generation:5;
    auto initial = streamEvent(binding, 1, generation, false);
    initial.current.eventKind = PointEventKind::SequenceOfEvents;
    QVERIFY(service.runtime().pointStore()->update(initial.current, initial.propagation));
    QTRY_COMPARE(service.pointSource()->latest().size(), 1);
    QTRY_COMPARE(queue.status().value("count").toInt(), 1);
    QVERIFY(service.canRecoveryAnchor());
    const QString capture = service.captureId();
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(directory.path(), "localhost", "client"));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> socket;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        socket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    auto hello = handshakeHello(); hello.appliedConfigRevision = "revision-4";
    hello.capabilities.insert("capabilityNegotiationV1");
    hello.capabilities.insert("alarmRecoveryAnchorV1");
    if(compact)hello.capabilities.insert("pointSnapshotCompactV2");
    if(coverageMode)hello.capabilities.insert("pointDependencyIsolationV1");
    auto welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    auto projects = welcome.value("projects").toArray();
    auto registered = projects.first().toObject(); registered["expectedConfigRevision"] = "revision-4";
    projects.replace(0, registered); welcome["projects"] = projects;
    welcome["negotiatedCapabilities"] = QJsonArray{"alarmRecoveryAnchorV1", "capabilityNegotiationV1"};
    if(compact){auto capabilities=welcome["negotiatedCapabilities"].toArray();capabilities.append("pointSnapshotCompactV2");welcome["negotiatedCapabilities"]=capabilities;}
    if(coverageMode){auto caps=welcome["negotiatedCapabilities"].toArray();caps.append("pointDependencyIsolationV1");welcome["negotiatedCapabilities"]=caps;}
    Scada::ManagedScadaTlsClient client(nullptr, 1500);
    QVERIFY(client.connectToScada("127.0.0.1", server.serverPort(), "localhost",
        testTlsConfiguration(directory.path(), "client", "localhost"), hello, &service));
    QTRY_VERIFY(socket);
    QByteArray buffer;
    QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QVector<QJsonObject> frames;
    for (int i = 0; i < 5; ++i) {
        const auto bytes = takeTlsFrame(socket, &buffer); QVERIFY(!bytes.isEmpty());
        frames.append(QJsonDocument::fromJson(bytes).object());
    }
    const auto anchor = frames.last();
    QCOMPARE(frames.first().value("schemaVersion").toInt(),coverageMode?3:compact?2:1);
    QCOMPARE(frames.at(2).value("sourceGenerations").toArray().size(),(coverageMode||compact)?0:1);
    QCOMPARE(anchor.value("messageType").toString(), QString("AlarmRecoveryAnchor"));
    QCOMPARE(anchor.value("captureId").toString(), capture);
    QCOMPARE(anchor.value("coverage").toString(), QString("soeOnly"));
    QCOMPARE(anchor.value("eventReplayFrom").toString(), QString("1"));
    QCOMPARE(anchor.value("eventNextSequence").toString(), QString("2"));
    QCOMPARE(anchor.value("pointStreamId"), frames.first().value("streamId"));
    QCOMPARE(anchor.value("snapshotId"), frames.first().value("snapshotId"));
    QCOMPARE(anchor.value("snapshotChunksSha256"), frames.at(3).value("chunksSha256"));
    if(coverageMode){QCOMPARE(anchor["schemaVersion"],QJsonValue(3));
        QCOMPARE(anchor["catalogSha256"],frames.first()["catalogSha256"]);
        QCOMPARE(frames.first()["pointCount"],QJsonValue(2));}
    auto update = streamEvent(binding, 2, generation, true);
    QVERIFY(service.runtime().pointStore()->update(update.current, update.propagation));
    if(coverageMode){const auto first=streamEvent(missing,service.runtime().pointStore()->sequence()+1,generation,true);
        QVERIFY(service.runtime().pointStore()->update(first.current,first.propagation));}
    QTest::qWait(50); QCOMPARE(socket->bytesAvailable(), qint64(0));
    QJsonObject pointAck{{"protocolVersion", "1"}, {"schemaVersion", 1}, {"messageType", "DataAck"},
        {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", hello.instanceId},
        {"configRevision", "revision-4"}, {"streamId", anchor.value("pointStreamId")},
        {"streamKind", "point"}, {"sessionEpoch", "7"}, {"nextSequence", "1"},
        {"level", "received"}, {"checkpointId", QJsonValue::Null}, {"committedConsumers", QJsonArray{}}};
    socket->write(tlsFrame(QJsonDocument(pointAck).toJson(QJsonDocument::Compact)));
    QTest::qWait(50); QCOMPARE(socket->bytesAvailable(), qint64(0));
    QJsonObject anchorAck{{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "AlarmRecoveryAnchorAck"}, {"anchorId", anchor.value("anchorId")},
        {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", hello.instanceId},
        {"configRevision", "revision-4"}, {"sessionEpoch", "7"}, {"status", "locallyPersisted"}};
    if(coverageMode && coverageMode!=3){anchorAck["schemaVersion"]=2;
        anchorAck["catalogSha256"]=coverageMode==2?QJsonValue(QString(64,'f')):anchor["catalogSha256"];}
    socket->write(tlsFrame(QJsonDocument(anchorAck).toJson(QJsonDocument::Compact)));
    if(coverageMode>=2){QTRY_VERIFY(!client.isReady());QCOMPARE(queue.status()["count"].toInt(),1);
        buffer+=socket->readAll();QVERIFY(!buffer.contains("PointDependencyEvidenceBatch"));
        QVERIFY(service.runtime().stop());return;}
    const auto batch = QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object();
    QCOMPARE(batch.value("messageType").toString(), QString(coverageMode?"PointDependencyEvidenceBatch":"PointUpdateBatch"));
    if(coverageMode){const auto changes=batch["changes"].toArray();QCOMPARE(changes.size(),2);
        QCOMPARE(changes[0].toObject()["kind"],QJsonValue("observation"));
        QCOMPARE(changes[1].toObject()["kind"],QJsonValue("baseline"));}
    else QVERIFY(batch.value("updates").toArray().first().toObject().value("value").toObject().value("value").toBool());
    QCOMPARE(queue.status().value("count").toInt(), 1); // Anchor receipt cannot clear SOE.
    anchorAck["anchorId"] = "different-anchor";
    socket->write(tlsFrame(QJsonDocument(anchorAck).toJson(QJsonDocument::Compact)));
    QTRY_VERIFY(!client.isReady());
    if(coverageMode){QVERIFY(service.runtime().stop());return;}
    socket = nullptr; buffer.clear();
    Scada::ManagedScadaTlsClient stalled(nullptr, 300);
    QVERIFY(stalled.connectToScada("127.0.0.1", server.serverPort(), "localhost",
        testTlsConfiguration(directory.path(), "client", "localhost"), hello, &service));
    QTRY_VERIFY(socket); QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    for (int i = 0; i < 5; ++i) QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!stalled.isReady(), 3000);
    socket = nullptr; buffer.clear();
    Scada::ManagedScadaTlsClient changedGeneration(nullptr, 1500);
    QVERIFY(changedGeneration.connectToScada("127.0.0.1", server.serverPort(), "localhost",
        testTlsConfiguration(directory.path(), "client", "localhost"), hello, &service));
    QTRY_VERIFY(socket); QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    for (int i = 0; i < 5; ++i) QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    const auto changed = streamEvent(binding, 3, 6, true);
    QVERIFY(service.runtime().pointStore()->update(changed.current, changed.propagation));
    QTRY_VERIFY(!changedGeneration.isReady());
    QVERIFY(service.canRecoveryAnchor()); // A new snapshot may establish the new source generation.
    const auto failed = streamEvent(binding, 4, 6, true);
    auto invalid = failed.current; invalid.eventKind = PointEventKind::SequenceOfEvents;
    invalid.quality.protocolRawCode.clear();
    QVERIFY(service.runtime().pointStore()->update(invalid, failed.propagation));
    QTRY_VERIFY(!service.canRecoveryAnchor());
    QCOMPARE(service.captureId(), capture);
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::managedPendingOutputDiagnosticsScale()
{
    auto model=projectWithDerivedOutput();
    const auto point=model.points.last();const auto binding=model.bindings.last();
    const auto mapping=model.mappings.first();
    model.points.removeLast();model.bindings.removeLast();model.mappings.clear();
    for(int i=0;i<100000;++i) {
        auto p=point;p.id={QString("output-point-%1").arg(i)};model.points.append(p);
        auto b=binding;b.id={QString("output-binding-%1").arg(i)};b.pointId=p.id;
        b.address=UdpPointAddress{QString("value-%1").arg(i)};model.bindings.append(b);
        auto m=mapping;m.id={QString("mapping-%1").arg(i)};m.targetPointId=p.id;model.mappings.append(m);
    }
    Scada::ManagedConfigService service;
    QVERIFY(service.runtime().load(model,{},std::make_shared<SimulatedFactory>()));
    const auto generation=service.captureFailureGeneration();int missing=0;
    connect(&service.runtime(),&ProjectRuntime::runtimeError,this,[&](const AppError &error){
        if(error.code==AppErrorCode::ReferenceNotFound)++missing;
    });
    QElapsedTimer timer;timer.start();QVERIFY(service.runtime().start());
    QTRY_COMPARE_WITH_TIMEOUT(service.runtime().state(),ProjectRuntimeState::Running,30000);
    QCOMPARE(missing,100000);QCOMPARE(service.captureFailureGeneration(),generation);
    qInfo()<<"100000 pending output diagnostics ms"<<timer.elapsed();QVERIFY(timer.elapsed()<30000);
    QVERIFY(service.runtime().stop());QTRY_COMPARE(service.runtime().state(),ProjectRuntimeState::Stopped);
}

void RuntimeTests::managedCaptureKeepsPendingOutputsButRejectsUnmatchedInput()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    PowerCommForwarder::DurableEventQueue queue;
    QSignalSpy ready(&queue, &PowerCommForwarder::DurableEventQueue::ready);
    QVERIFY(queue.open(directory.filePath(QStringLiteral("events.db"))));
    QTRY_COMPARE(ready.size(), 1);
    QVERIFY(ready.first().first().toBool());
    const auto model = projectWithDerivedOutput();
    const auto inputBinding = model.bindings.first();
    const auto outputBinding = model.bindings.last();
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()), &prepared));
    const auto path = directory.filePath(QStringLiteral("applied.json"));
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    Scada::ManagedConfigService service(5000, path);
    service.setEventQueue(&queue);
    const auto beforeRestore = service.captureFailureGeneration();
    auto factory = std::make_shared<SimulatedFactory>();
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    QSignalSpy errors(&service.runtime(), &ProjectRuntime::runtimeError);
    QSignalSpy invalidated(&service, &Scada::ManagedConfigService::recoveryCaptureInvalidated);
    QVERIFY(service.restore(QStringLiteral("node-1"), factory));
    QTRY_COMPARE(restored.size(), 1);
    QVERIFY(restored.first().first().toBool());
    // No synthetic runtime error: output startup really tries to synchronize
    // before the first input exists and produces the Framework diagnostic.
    QTRY_VERIFY(std::any_of(errors.cbegin(), errors.cend(), [&](const auto &arguments) {
        const auto error = qvariant_cast<AppError>(arguments.first());
        return error.code == AppErrorCode::ReferenceNotFound
            && error.context.size() == 3
            && error.context.value(QStringLiteral("bindingId")).toString() == outputBinding.id.value
            && error.context.value(QStringLiteral("pointId")).toString() == outputBinding.pointId.value
            && error.context.value(QStringLiteral("channelId")).toString() == outputBinding.channelId.value;
    }));
    QVERIFY(!service.runtime().pointStore()->value(outputBinding.pointId));
    QVERIFY(service.pointSource()->latest().isEmpty());
    QVERIFY(service.canRecoveryAnchor());
    QCOMPARE(service.captureFailureGeneration(), beforeRestore + 1); // attachCapture establishes a new capture.
    QCOMPARE(invalidated.size(), 1);
    const auto capture = service.captureId();
    const auto failureGeneration = service.captureFailureGeneration();
    QVERIFY(!capture.isEmpty());
    auto *input = factory->endpoints.value(inputBinding.channelId.value);
    QVERIFY(input);
    const auto observation = [&](bool value, PointEventKind kind) {
        EndpointDataEvent event;
        event.channelId = inputBinding.channelId;
        event.generation = input->generation();
        event.address = inputBinding.address;
        event.value = value;
        event.quality.validity = Validity::Good;
        event.quality.protocolRawCode = QByteArray(1, char(0));
        event.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
        event.eventKind = kind;
        return event;
    };
    input->dataReceived(observation(true, PointEventKind::SequenceOfEvents));
    QTRY_COMPARE(service.pointSource()->lastStoreSequence(), quint64(2));
    QTRY_COMPARE(queue.status().value(QStringLiteral("count")).toInt(), 1);
    const auto derived = service.runtime().pointStore()->value(outputBinding.pointId);
    QVERIFY(derived);
    QCOMPARE(std::get<bool>(derived->value), false);
    QCOMPARE(service.pointSource()->latest().size(), 1);
    QVERIFY(!service.pointSource()->latest().contains(outputBinding.pointId.value));
    QVERIFY(service.canRecoveryAnchor());
    QCOMPARE(service.captureFailureGeneration(), failureGeneration);
    input->dataReceived(observation(false, PointEventKind::CurrentValue));
    QTRY_COMPARE(service.pointSource()->lastStoreSequence(), quint64(4));
    QVERIFY(service.canRecoveryAnchor());
    QCOMPARE(service.captureFailureGeneration(), failureGeneration);
    QCOMPARE(invalidated.size(), 1);

    // A genuine unmatched input emits the same error code, with a different
    // source context, and must still invalidate the original capture forever.
    const auto priorErrors = errors.size();
    auto unmatched = observation(true, PointEventKind::SequenceOfEvents);
    unmatched.address = Iec104Address{65432, 1};
    input->dataReceived(unmatched);
    QTRY_COMPARE(errors.size(), priorErrors + 1);
    const auto rejected = qvariant_cast<AppError>(errors.last().first());
    QCOMPARE(rejected.code, AppErrorCode::ReferenceNotFound);
    QVERIFY(rejected.context.contains(QStringLiteral("address")));
    QVERIFY(rejected.context.contains(QStringLiteral("generation")));
    QVERIFY(!service.canRecoveryAnchor());
    QCOMPARE(service.captureFailureGeneration(), failureGeneration + 1);
    QCOMPARE(invalidated.size(), 2);
    input->dataReceived(observation(true, PointEventKind::SequenceOfEvents));
    QTRY_COMPARE(service.pointSource()->lastStoreSequence(), quint64(6));
    QTRY_COMPARE(queue.status().value(QStringLiteral("count")).toInt(), 2);
    QVERIFY(service.pointSource()->canStream());
    QVERIFY(!service.canRecoveryAnchor());
    QCOMPARE(service.captureId(), capture);
    QCOMPARE(service.captureFailureGeneration(), failureGeneration + 1);
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::managedPointSourceKeepsPreSessionProvenance()
{
    ProjectModel model = project();
    PointBinding binding = streamBinding(1);
    binding.channelId = {QStringLiteral("input")};
    PointDefinition point;
    point.id = binding.pointId;
    point.name = QStringLiteral("status");
    point.kind = PointKind::Status;
    point.valueType = ValueType::Boolean;
    model.points.append(point);
    model.bindings.append(binding);
    const auto validation = ProjectValidator().validate(model);
    QVERIFY2(validation.isValid(), qPrintable(validation.issues.isEmpty()
        ? QStringLiteral("unknown") : validation.issues.first().message));
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    ForwardRuntimeHost host;
    const auto loaded = host.load(encoded.value(), std::make_shared<SimulatedFactory>());
    QVERIFY2(loaded, qPrintable(loaded.error().message + QStringLiteral(" ")
                               + QString::fromUtf8(QJsonDocument::fromVariant(
                                   loaded.error().context).toJson(QJsonDocument::Compact))));
    Scada::ManagedPointSource source;
    QVERIFY(source.attach(&host.runtime()));
    QVERIFY(source.canStream());

    const PointStoreEvent first = streamEvent(binding, 1, 5, true);
    QVERIFY(host.runtime().pointStore()->update(first.current,
                                                first.propagation));
    QTRY_COMPARE_WITH_TIMEOUT(source.latest().size(), 1, 5000);
    QCOMPARE(source.lastStoreSequence(), quint64(1));

    Scada::PointStreamJournal journal;
    Scada::PointSnapshotIdentity identity{
        QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-4"),
        QStringLiteral("stream-1"), QStringLiteral("snapshot-1")};
    QString error;
    QVERIFY(journal.begin(identity, source.bindings(),
                          source.lastStoreSequence(), &error));
    QVERIFY(journal.seed(source.latest(), &error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY2(journal.freezeSnapshot(4096, &snapshot, &error), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(snapshot.begin).object().value(
        QStringLiteral("nextSequence")).toString(), QStringLiteral("1"));
    Scada::PointStreamJournal legacy;
    QVERIFY(legacy.begin(identity, source.bindings(), source.lastStoreSequence(), &error));
    QVERIFY(legacy.seed(source.latest(), &error));
    Scada::EncodedPointSnapshot legacySnapshot;
    QVERIFY(legacy.freezeSnapshot(4096, &legacySnapshot, &error));
    const auto observation = QObject::connect(
        &source, &Scada::ManagedPointSource::projectedObserved, &source,
        [&](const Scada::ProjectedPointObservation &projected) {
            QJsonObject expected;
            QVERIFY(Scada::PointObservationProjector::projectUpdate(projected.event(), binding, 87, &expected));
            QCOMPARE(projected.update(87), expected);
            QVERIFY(journal.observe(projected, &error));
            QVERIFY(legacy.observe(projected.event(), &error));
        });
    const PointStoreEvent second = streamEvent(binding, 2, 5, false);
    QVERIFY(host.runtime().pointStore()->update(second.current,
                                                second.propagation));
    QTRY_COMPARE_WITH_TIMEOUT(journal.pendingCount(), 1, 5000);
    QByteArray batch;
    QVERIFY(journal.previewBatch(4096, &batch, &error));
    QCOMPARE(QJsonDocument::fromJson(batch).object().value(
        QStringLiteral("updates")).toArray().first().toObject().value(
        QStringLiteral("sequence")).toString(), QStringLiteral("1"));
    QByteArray legacyBatch;
    QVERIFY(legacy.previewBatch(4096, &legacyBatch, &error));
    QCOMPARE(batch, legacyBatch);
    QVERIFY(legacy.confirmBatch(&error));
    QVERIFY(journal.confirmBatch(&error));
    QSignalSpy originalSoe(host.runtime().pointStore(), &PointRuntimeStore::soeObserved);
    PointStoreEvent soe = streamEvent(binding, 3, 5, true);
    soe.current.eventKind = PointEventKind::SequenceOfEvents;
    QVERIFY(host.runtime().pointStore()->update(soe.current, soe.propagation));
    QTRY_COMPARE_WITH_TIMEOUT(journal.pendingCount(), 1, 5000);
    QVERIFY(source.canStream());
    QVERIFY(!source.needsResubscribe());
    QCOMPARE(source.lastStoreSequence(), quint64(3));
    QCOMPARE(source.latest().value(binding.pointId.value).current.eventKind,
             PointEventKind::CurrentValue);
    QTRY_COMPARE_WITH_TIMEOUT(originalSoe.size(), 1, 5000);
    QCOMPARE(qvariant_cast<PointStoreEvent>(originalSoe.first().first()).current.eventKind,
             PointEventKind::SequenceOfEvents);
    QVERIFY(journal.previewBatch(4096, &batch, &error));
    QVERIFY(legacy.previewBatch(4096, &legacyBatch, &error));
    QCOMPARE(batch, legacyBatch);
    const auto soeState = QJsonDocument::fromJson(batch).object()
        .value(QStringLiteral("updates")).toArray().first().toObject();
    QCOMPARE(soeState.value(QStringLiteral("sequence")).toString(), QStringLiteral("2"));
    QCOMPARE(soeState.value(QStringLiteral("value")).toObject().value(QStringLiteral("value")).toBool(), true);
    QObject::disconnect(observation);
    PointStoreEvent invalid = streamEvent(binding, 4, 5, false);
    invalid.propagation.originBindingId = {QStringLiteral("wrong-binding")};
    QVERIFY(host.runtime().pointStore()->update(invalid.current, invalid.propagation));
    QTRY_VERIFY_WITH_TIMEOUT(source.latest().isEmpty(), 5000);
    QVERIFY(source.canStream());
    QVERIFY(!source.needsResubscribe());
    // Recovery arrives before the next TLS session. Preserve its provenance
    // without a second observation or resubscribing to PointRuntimeStore.
    const PointStoreEvent recovered = streamEvent(binding, 5, 6, false);
    QVERIFY(host.runtime().pointStore()->update(recovered.current,
                                                recovered.propagation));
    QTRY_COMPARE_WITH_TIMEOUT(source.latest().size(), 1, 5000);
    QCOMPARE(source.lastStoreSequence(), quint64(5));
    QCOMPARE(source.latest().value(binding.pointId.value).propagation.originGeneration,
             quint64(6));
    Scada::PointStreamJournal resumed;
    identity.streamId = QStringLiteral("recovered-stream");
    identity.snapshotId = QStringLiteral("recovered-snapshot");
    QVERIFY(resumed.begin(identity, source.bindings(), source.lastStoreSequence(), &error));
    QVERIFY(resumed.seed(source.latest(), &error));
    QVERIFY2(resumed.freezeSnapshot(4096, &snapshot, &error), qPrintable(error));
    source.detach();
}

void RuntimeTests::managedPointSourceConsumesOwnerBurstsAndRejectsOldQueuedNotifications()
{
    auto model=project();auto binding=streamBinding(1);binding.channelId={QStringLiteral("input")};
    PointDefinition point;point.id=binding.pointId;point.name="Burst";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;
    model.points.append(point);model.bindings.append(binding);
    ProjectRuntime runtime;QVERIFY(runtime.load(model,{},std::make_shared<SimulatedFactory>()));
    auto *store=runtime.pointStore();const auto baseline=streamEvent(binding,1,7,true);
    QVERIFY(store->update(baseline.current,baseline.propagation)); // notification is still queued
    Scada::ManagedPointSource source;QVERIFY(source.attach(&runtime));
    QCOMPARE(source.deliveryStatus()["mode"].toString(),QStringLiteral("store_owner_notification"));
    QSignalSpy observed(&source,&Scada::ManagedPointSource::observed),raw(&source,&Scada::ManagedPointSource::rawObserved),invalid(&source,&Scada::ManagedPointSource::invalidated);
    const auto clock=QDateTime::currentDateTimeUtc();
    for(int i=0;i<512;++i){
        auto event=streamEvent(binding,quint64(i+2),7,bool((i/3)%2));
        event.current.receiveTimestamp.absoluteUtc=clock.addMSecs(i);
        auto sourceTime=event.current.receiveTimestamp;sourceTime.absoluteUtc=clock.addSecs(2*(i/3)+(i%3?1:0));
        event.current.sourceTimestamp=sourceTime;
        if(i%7==0)event.current.eventKind=PointEventKind::SequenceOfEvents;
        // An all-point queued subscription rejects at 256 before the event
        // loop can deliver it; owner notifications retain the Store budget.
        QVERIFY(store->update(event.current,event.propagation));
    }
    QTRY_COMPARE(observed.size(),512);QCOMPARE(raw.size(),512);QCOMPARE(invalid.size(),0);
    for(int i=0;i<512;++i){
        const auto current=qvariant_cast<PointStoreEvent>(observed[i][0]);
        const auto original=qvariant_cast<PointStoreEvent>(raw[i][0]);
        QCOMPARE(current.sequence,quint64(i+2));QCOMPARE(original.sequence,current.sequence);
        QCOMPARE(current.current.eventKind,PointEventKind::CurrentValue);
        QCOMPARE(original.current.eventKind,i%7==0?PointEventKind::SequenceOfEvents:PointEventKind::CurrentValue);
    }
    auto pending=streamEvent(binding,514,7,false);QVERIFY(store->update(pending.current,pending.propagation));
    source.detach();QVERIFY(source.attach(&runtime)); // pending old delivery belongs to the new baseline
    auto fresh=streamEvent(binding,515,8,true);QVERIFY(store->update(fresh.current,fresh.propagation));
    QTRY_COMPARE(observed.size(),513);QCOMPARE(qvariant_cast<PointStoreEvent>(observed.last()[0]).sequence,quint64(515));
    QCOMPARE(source.lastStoreSequence(),quint64(515));QCOMPARE(invalid.size(),0);
    bool reattached=false;const auto reentrant=connect(&source,&Scada::ManagedPointSource::rawObserved,&source,[&]{
        source.detach();reattached=source.attach(&runtime);
    });
    QVERIFY(store->update(fresh.current,fresh.propagation));QTRY_VERIFY(reattached);
    QCOMPARE(source.lastStoreSequence(),quint64(516));QVERIFY(source.latest().isEmpty());QCOMPARE(observed.size(),513);
    disconnect(reentrant);QVERIFY(store->update(fresh.current,fresh.propagation));QTRY_COMPARE(observed.size(),514);
    QCOMPARE(source.lastStoreSequence(),quint64(517));
    // The Framework's original global bound is still effective.
    for(int i=0;i<PointRuntimeStore::MaximumPendingEvents;++i)QVERIFY(store->update(fresh.current,fresh.propagation));
    const auto full=store->update(fresh.current,fresh.propagation);QVERIFY(!full);QCOMPARE(full.error().code,AppErrorCode::QueueFull);
    source.detach();
}

void RuntimeTests::managedPointSourceStreamsInputsWhileDerivedEventsAdvanceStoreCursor()
{
    ProjectModel model = project();
    PointBinding inputBinding = streamBinding(1);
    inputBinding.channelId = {QStringLiteral("input")};
    PointDefinition original;
    original.id = inputBinding.pointId;
    original.name = QStringLiteral("original logical point");
    original.kind = PointKind::Status;
    original.valueType = ValueType::Boolean;
    PointDefinition derived = original;
    derived.id = {QStringLiteral("forward-derived")};
    derived.name = QStringLiteral("runtime-only output");
    model.points = {original, derived};
    ChannelDefinition output;
    output.id = {QStringLiteral("output")};
    output.name = QStringLiteral("local UDP output");
    output.protocol = ProtocolKind::Udp;
    output.role = ChannelRole::Sender;
    UdpSenderConfig udp;
    udp.remoteAddress = QStringLiteral("127.0.0.1");
    udp.remotePort = 19001;
    output.config = udp;
    model.channels.append(output);
    PointBinding outputBinding;
    outputBinding.id = {QStringLiteral("output-binding")};
    outputBinding.pointId = derived.id;
    outputBinding.channelId = output.id;
    outputBinding.mode = BindingMode::DataOutput;
    outputBinding.address = UdpPointAddress{QStringLiteral("position")};
    model.bindings = {inputBinding, outputBinding};
    MappingGroupDefinition group;
    group.id = {QStringLiteral("inversion")};
    group.name = QStringLiteral("inversion");
    model.mappingGroups = {group};
    MappingRule mapping;
    mapping.id = {QStringLiteral("invert")};
    mapping.sourcePointId = original.id;
    mapping.targetPointId = derived.id;
    mapping.operation = MappingOperation::BoolInvert;
    mapping.groupId = group.id;
    model.mappings = {mapping};
    ForwardRule route;
    route.id = {QStringLiteral("route")};
    route.sourceChannelId = inputBinding.channelId;
    route.targetChannelId = output.id;
    route.mappingGroupId = group.id;
    route.sendPolicy.mode = ForwardSendMode::EveryUpdate;
    model.forwardRules = {route};
    auto factory = std::make_shared<SimulatedFactory>();
    ProjectRuntime runtime;
    const auto loaded = runtime.load(model, {}, factory);
    QVERIFY2(loaded, qPrintable(loaded.error().message));
    Scada::ManagedPointSource source;
    QVERIFY(source.attach(&runtime));
    QVERIFY(source.canStream());
    QCOMPARE(source.bindings().size(), 1);
    QVERIFY(source.bindings().contains(original.id.value));
    QVERIFY(!source.bindings().contains(derived.id.value));
    QSignalSpy observed(&source, &Scada::ManagedPointSource::observed);
    QSignalSpy raw(&source, &Scada::ManagedPointSource::rawObserved);
    QSignalSpy invalidated(&source, &Scada::ManagedPointSource::invalidated);
    QVERIFY(runtime.start());
    QTRY_COMPARE(runtime.state(), ProjectRuntimeState::Running);
    auto *input = factory->endpoints.value(inputBinding.channelId.value);
    QVERIFY(input);
    const auto emitInput = [&](bool value, PointEventKind kind) {
        EndpointDataEvent event;
        event.channelId = inputBinding.channelId;
        event.generation = input->generation();
        event.address = inputBinding.address;
        event.value = value;
        event.quality.protocolRawCode = QByteArray(1, char(0));
        event.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
        event.eventKind = kind;
        input->dataReceived(event);
    };
    emitInput(true, PointEventKind::CurrentValue);
    QTRY_COMPARE(observed.size(), 2); // source then genuinely mapped output
    QCOMPARE(raw.size(), 1);
    QCOMPARE(source.lastStoreSequence(), quint64(2));
    QCOMPARE(source.latest().size(), 1);
    QVERIFY(!source.latest().contains(derived.id.value));
    QVERIFY(runtime.pointStore()->value(derived.id).has_value());
    QCOMPARE(std::get<bool>(runtime.pointStore()->value(derived.id)->value), false);

    Scada::PointStreamJournal journal;
    Scada::PointSnapshotIdentity identity{QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-1"),
        QStringLiteral("derived-stream"), QStringLiteral("derived-snapshot")};
    QString error;
    QVERIFY2(journal.begin(identity, source.bindings(), source.lastStoreSequence(), &error), qPrintable(error));
    QVERIFY2(journal.seed(source.latest(), &error), qPrintable(error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY2(journal.freezeSnapshot(4096, &snapshot, &error), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(snapshot.begin).object()[QStringLiteral("pointCount")].toInt(), 1);
    QCOMPARE(snapshot.chunks.size(), 1);
    const auto snapshotPoints = QJsonDocument::fromJson(snapshot.chunks.first()).object()[QStringLiteral("points")].toArray();
    QCOMPARE(snapshotPoints.size(), 1);
    QCOMPARE(snapshotPoints.first().toObject()[QStringLiteral("pointId")].toString(), original.id.value);
    const auto connection = QObject::connect(&source, &Scada::ManagedPointSource::projectedObserved,
        &source, [&](const Scada::ProjectedPointObservation &event) { QVERIFY2(journal.observe(event, &error), qPrintable(error)); });
    emitInput(false, PointEventKind::SequenceOfEvents);
    QTRY_COMPARE(observed.size(), 4);
    QCOMPARE(journal.pendingCount(), 1);
    QCOMPARE(raw.size(), 2);
    QCOMPARE(qvariant_cast<PointStoreEvent>(raw.last().first()).current.eventKind,
             PointEventKind::SequenceOfEvents);
    QCOMPARE(source.latest().value(original.id.value).current.eventKind, PointEventKind::CurrentValue);
    emitInput(true, PointEventKind::CurrentValue);
    QTRY_COMPARE(observed.size(), 6);
    QCOMPARE(raw.size(), 3);
    QCOMPARE(source.lastStoreSequence(), quint64(6));
    QCOMPARE(journal.pendingCount(), 2); // no derived wire update, no store gap
    QCOMPARE(invalidated.size(), 0);
    QVERIFY(source.canStream());
    QByteArray batch;
    QVERIFY2(journal.previewBatch(4096, &batch, &error), qPrintable(error));
    const auto updates = QJsonDocument::fromJson(batch).object()[QStringLiteral("updates")].toArray();
    QCOMPARE(updates.size(), 2);
    for (qsizetype index = 0; index < updates.size(); ++index) {
        const auto update = updates[index].toObject();
        QCOMPARE(update[QStringLiteral("pointId")].toString(), original.id.value);
        QCOMPARE(update[QStringLiteral("sequence")].toString(), QString::number(index + 1));
    }
    QVERIFY(journal.confirmBatch(&error));
    QObject::disconnect(connection);
    source.detach();
    QVERIFY(runtime.stop());
}

void RuntimeTests::managedPointSourceDoesNotSilentlySkipUnsupportedEnabledInputs()
{
    auto model = project();
    auto input = streamBinding(1);
    input.channelId = model.channels.first().id;
    PointDefinition supported;
    supported.id = input.pointId;
    supported.name = QStringLiteral("supported");
    PointDefinition unsupported = supported;
    unsupported.id = {QStringLiteral("udp-input")};
    unsupported.name = QStringLiteral("unsupported input");
    model.points = {supported, unsupported};
    ChannelDefinition receiver;
    receiver.id = {QStringLiteral("udp-receiver")};
    receiver.name = QStringLiteral("UDP receiver");
    receiver.protocol = ProtocolKind::Udp;
    receiver.role = ChannelRole::Receiver;
    UdpReceiverConfig udp;
    udp.listenAddress = QStringLiteral("127.0.0.1");
    udp.listenPort = 19002;
    receiver.config = udp;
    model.channels.append(receiver);
    PointBinding udpInput;
    udpInput.id = {QStringLiteral("udp-input-binding")};
    udpInput.pointId = unsupported.id;
    udpInput.channelId = receiver.id;
    udpInput.address = UdpPointAddress{QStringLiteral("unsupported")};
    model.bindings = {input, udpInput};
    ProjectRuntime runtime;
    const auto loaded = runtime.load(model, {}, std::make_shared<SimulatedFactory>());
    QVERIFY2(loaded, qPrintable(loaded.error().message));
    Scada::ManagedPointSource source;
    QVERIFY(source.attach(&runtime));
    QVERIFY(!source.canStream());
    QVERIFY(source.bindings().isEmpty());
}

void RuntimeTests::journalRejectsGenerationRegressionAndSoe()
{
    Scada::PointSnapshotIdentity identity{
        QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-4"),
        QStringLiteral("stream-1"), QStringLiteral("snapshot-1")};
    const PointBinding binding = streamBinding(1);
    const QHash<QString, PointBinding> bindings{{binding.pointId.value, binding}};
    Scada::PointStreamJournal journal;
    QString error;
    QVERIFY(journal.begin(identity, bindings, 0, &error));
    QVERIFY(journal.observe(streamEvent(binding, 1, 5, true), &error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY(journal.freezeSnapshot(4096, &snapshot, &error));
    QVERIFY(!journal.confirmBatch(&error));
    QCOMPARE(error, QStringLiteral("NO_PREVIEWED_BATCH"));
    QVERIFY(!journal.observe(streamEvent(binding, 2, 4, false), &error));
    QCOMPARE(error, QStringLiteral("SOURCE_GENERATION_REGRESSION"));
    QCOMPARE(journal.state(), Scada::PointStreamJournal::State::ResyncRequired);

    identity.streamId = QStringLiteral("stream-2");
    identity.snapshotId = QStringLiteral("snapshot-2");
    QVERIFY(journal.begin(identity, bindings, 2, &error));
    QVERIFY(journal.observe(streamEvent(binding, 3, 5, true), &error));
    QVERIFY(journal.freezeSnapshot(4096, &snapshot, &error));
    PointStoreEvent soe = streamEvent(binding, 4, 5, false);
    soe.current.eventKind = PointEventKind::SequenceOfEvents;
    QVERIFY(!journal.observe(soe, &error));
    QCOMPARE(error, QStringLiteral("SOE_REQUIRES_EVENT_STREAM"));
    QCOMPARE(journal.pendingCount(), 0);

    identity.streamId = QStringLiteral("stream-3");
    identity.snapshotId = QStringLiteral("snapshot-3");
    QVERIFY(journal.begin(identity, bindings, 4, &error));
    QVERIFY(journal.observe(streamEvent(binding, 5, 5, true), &error));
    QVERIFY(journal.freezeSnapshot(4096, &snapshot, &error));
    QVERIFY(journal.observe(streamEvent(binding, 6, 5, false), &error));
    QByteArray payload;
    quint64 lastSequence = 99;
    QVERIFY(!journal.previewBatch(1, &payload, &error, &lastSequence));
    QCOMPARE(lastSequence, quint64(0));
    QCOMPARE(error, QStringLiteral("POINT_UPDATE_TOO_LARGE"));
    QCOMPARE(journal.state(), Scada::PointStreamJournal::State::ResyncRequired);
}

void RuntimeTests::journalsContiguousUpdatesAfterFrozenSnapshot()
{
    Scada::PointSnapshotIdentity identity{
        QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-4"),
        QStringLiteral("stream-1"), QStringLiteral("snapshot-1")};
    const PointBinding first = streamBinding(1);
    const PointBinding second = streamBinding(2);
    QHash<QString, PointBinding> bindings{
        {first.pointId.value, first}, {second.pointId.value, second}};
    Scada::PointStreamJournal journal;
    QString error;
    QVERIFY2(journal.begin(identity, bindings, 0, &error), qPrintable(error));
    QVERIFY(journal.observe(streamEvent(first, 1, 5, true), &error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY(!journal.freezeSnapshot(4096, &snapshot, &error));
    QCOMPARE(error, QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE"));
    QVERIFY(journal.observe(streamEvent(second, 2, 7, false), &error));
    QVERIFY2(journal.freezeSnapshot(4096, &snapshot, &error), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(snapshot.begin).object().value(
        QStringLiteral("nextSequence")).toString(), QStringLiteral("1"));
    QVERIFY(journal.observe(streamEvent(first, 3, 5, false), &error));
    QVERIFY(journal.observe(streamEvent(second, 4, 8, true), &error));
    QCOMPARE(journal.pendingCount(), 2);
    QByteArray full;
    quint64 lastSequence = 0;
    QVERIFY(journal.previewBatch(4096, &full, &error, &lastSequence));
    QCOMPARE(lastSequence, quint64(2));
    const QJsonArray updates = QJsonDocument::fromJson(full).object().value(
        QStringLiteral("updates")).toArray();
    QCOMPARE(updates.size(), 2);
    QCOMPARE(updates.first().toObject().value(QStringLiteral("sequence")).toString(),
             QStringLiteral("1"));
    QCOMPARE(updates.last().toObject().value(QStringLiteral("sequence")).toString(),
             QStringLiteral("2"));
    QJsonObject one = QJsonDocument::fromJson(full).object();
    one.insert(QStringLiteral("updates"), QJsonArray{updates.first()});
    const int oneBytes = QJsonDocument(one).toJson(QJsonDocument::Compact).size();
    QByteArray firstBatch;
    QVERIFY(journal.previewBatch(oneBytes, &firstBatch, &error, &lastSequence));
    QCOMPARE(lastSequence, quint64(1));
    QCOMPARE(QJsonDocument::fromJson(firstBatch).object().value(
        QStringLiteral("updates")).toArray().size(), 1);
    QVERIFY(journal.confirmBatch(&error));
    QCOMPARE(journal.pendingCount(), 1);
    QByteArray secondBatch;
    QVERIFY(journal.previewBatch(4096, &secondBatch, &error, &lastSequence));
    QCOMPARE(lastSequence, quint64(2));
    QCOMPARE(QJsonDocument::fromJson(secondBatch).object().value(
        QStringLiteral("updates")).toArray().first().toObject().value(
        QStringLiteral("sequence")).toString(), QStringLiteral("2"));
    QVERIFY(journal.confirmBatch(&error));
    QCOMPARE(journal.pendingCount(), 0);
    QVERIFY(!journal.previewBatch(4096, &secondBatch, &error, &lastSequence));
    QCOMPARE(lastSequence, quint64(0));

    PointStoreEvent unrelated = streamEvent(first, 5, 5, false);
    unrelated.current.pointId = {QStringLiteral("mapped-output")};
    QVERIFY(journal.observe(unrelated, &error));
    QVERIFY(journal.observe(streamEvent(first, 6, 5, true), &error));
    QVERIFY(journal.previewBatch(4096, &secondBatch, &error, &lastSequence));
    QCOMPARE(lastSequence, quint64(3));
    QCOMPARE(QJsonDocument::fromJson(secondBatch).object().value(
        QStringLiteral("updates")).toArray().first().toObject().value(
        QStringLiteral("sequence")).toString(), QStringLiteral("3"));
}

void RuntimeTests::handoffPreviewRetainsJournalAndHonorsCapacity()
{
    using Journal = Scada::PointStreamJournal;
    constexpr int groups = Journal::MaximumHandoffBatches;
    const auto binding = streamBinding(1);
    const QHash<QString, PointBinding> bindings{{binding.pointId.value, binding}};
    const Scada::PointSnapshotIdentity identity{"project-a", "node-1", "instance-1",
        "revision-4", "stream-1", "snapshot-1"};
    Journal journal(groups + 1, 2 * 1024 * 1024);
    QString error;
    QByteArray payload;
    QVERIFY(journal.begin(identity, bindings, 0, &error));
    QVERIFY(journal.observe(streamEvent(binding, 1, 5, false), &error));
    QVERIFY(!journal.prepareHandoffPreview(4096, &payload, &error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY(journal.freezeSnapshot(4096, &snapshot, &error));
    for (int i = 1; i <= groups; ++i) {
        QVERIFY(journal.observe(streamEvent(binding, i + 1, 5, i % 2), &error));
        const auto bytes = journal.pendingBytes();
        QVERIFY(bytes > 0);
        if (i == 1) {
            QVERIFY(!journal.prepareHandoffPreview(1, &payload, &error));
            QCOMPARE(error, QString("HANDOFF_PREVIEW_TOO_LARGE"));
            QCOMPARE(journal.previewedUpdates(), 0);
        }
        QVERIFY2(journal.prepareHandoffPreview(4096, &payload, &error), qPrintable(error));
        QVERIFY(payload.size() <= 4096);
        const auto preview = QJsonDocument::fromJson(payload).object();
        QCOMPARE(preview["messageType"], QJsonValue("PointPreviewBatch"));
        const auto updates = preview["updates"].toArray();
        QCOMPARE(updates.size(), 1);
        QCOMPARE(updates.first().toObject()["sequence"], QJsonValue(QString::number(i)));
        QVERIFY(!journal.confirmBatch(&error));
        QCOMPARE(journal.pendingBytes(), bytes);
        QCOMPARE(journal.pendingCount(), i);
        QCOMPARE(journal.previewedUpdates(), i);
        QCOMPARE(journal.nextStreamSequence(), quint64(i + 1));
    }
    // Reaching the preview cap leaves the last ordinary update deliverable.
    QVERIFY(journal.observe(streamEvent(binding, groups + 2, 5, true), &error));
    QVERIFY(!journal.prepareHandoffPreview(4096, &payload, &error));
    QCOMPARE(journal.state(), Journal::State::SnapshotReady);
    QCOMPARE(journal.pendingCount(), groups + 1);
    QCOMPARE(journal.previewedUpdates(), groups);
    for (int i = 1; i <= groups + 1; ++i) {
        quint64 last = 0;
        const auto bytes = journal.pendingBytes();
        QVERIFY(journal.previewBatch(4096, &payload, &error, &last));
        QCOMPARE(last, quint64(i));
        const auto business = QJsonDocument::fromJson(payload).object();
        QCOMPARE(business["messageType"], QJsonValue("PointUpdateBatch"));
        QCOMPARE(business["updates"].toArray().size(), 1);
        QCOMPARE(journal.pendingBytes(), bytes);
        QVERIFY(journal.confirmBatch(&error));
        QVERIFY(journal.pendingBytes() < bytes);
        QCOMPARE(journal.previewedUpdates(), qMax(0, groups - i));
    }
    QCOMPARE(journal.pendingCount(), 0);
    QCOMPARE(journal.pendingBytes(), 0);
}

void RuntimeTests::journalOverflowAndStoreGapRequireNewStream()
{
    Scada::PointSnapshotIdentity identity{
        QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-4"),
        QStringLiteral("stream-1"), QStringLiteral("snapshot-1")};
    const PointBinding binding = streamBinding(1);
    const QHash<QString, PointBinding> bindings{{binding.pointId.value, binding}};
    Scada::PointStreamJournal journal(1);
    QString error;
    QVERIFY(journal.begin(identity, bindings, 0, &error));
    QVERIFY(journal.observe(streamEvent(binding, 1, 5, true), &error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY(journal.freezeSnapshot(4096, &snapshot, &error));
    QVERIFY(journal.observe(streamEvent(binding, 2, 5, false), &error));
    QByteArray payload;
    QVERIFY(journal.prepareHandoffPreview(4096, &payload, &error));
    QCOMPARE(journal.previewedUpdates(), 1);
    QVERIFY(!journal.observe(streamEvent(binding, 3, 5, true), &error));
    QCOMPARE(error, QStringLiteral("STREAM_QUEUE_OVERFLOW"));
    QCOMPARE(journal.state(), Scada::PointStreamJournal::State::ResyncRequired);
    QCOMPARE(journal.pendingCount(), 0);
    QCOMPARE(journal.previewedUpdates(), 0);
    QVERIFY(!journal.prepareHandoffPreview(4096, &payload, &error));
    QVERIFY(!journal.previewBatch(4096, &payload, &error));
    QVERIFY(!journal.begin(identity, bindings, 3, &error));
    QCOMPARE(error, QStringLiteral("STREAM_CONTEXT_INVALID"));
    identity.streamId = QStringLiteral("stream-2");
    identity.snapshotId = QStringLiteral("snapshot-2");
    QVERIFY(journal.begin(identity, bindings, 3, &error));
    QVERIFY(!journal.observe(streamEvent(binding, 5, 5, true), &error));
    QCOMPARE(error, QStringLiteral("STORE_SEQUENCE_GAP"));
    QCOMPARE(journal.state(), Scada::PointStreamJournal::State::ResyncRequired);
}

void RuntimeTests::encodesBoundedPointSnapshotWithDigest()
{
    Scada::PointSnapshotIdentity identity{
        QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-4"),
        QStringLiteral("stream-1"), QStringLiteral("snapshot-1")};
    QHash<QString, PointBinding> bindings;
    QVector<PointStoreEvent> observations;
    for (int i = 1; i <= 3; ++i) {
        PointBinding binding;
        binding.id = {QStringLiteral("binding-%1").arg(i)};
        binding.pointId = {QStringLiteral("point-%1").arg(i)};
        binding.channelId = {QStringLiteral("channel-1")};
        binding.address = Iec104Address{quint32(i), 31};
        bindings.insert(binding.pointId.value, binding);
        PointStoreEvent event;
        event.current.pointId = binding.pointId;
        event.current.value = qint64(i % 4);
        event.current.quality.protocolRawCode = QByteArray(1, char(0));
        event.current.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
        event.propagation.originBindingId = binding.id;
        event.propagation.originChannelId = binding.channelId;
        event.propagation.originGeneration = 8;
        observations.push_back(event);
    }
    Scada::EncodedPointSnapshot full;
    QString error;
    QVERIFY2(Scada::PointSnapshotEncoder::encode(
        identity, bindings, observations, 42, 1024 * 1024, &full, &error),
        qPrintable(error));
    QCOMPARE(full.chunks.size(), 1);
    QJsonObject allChunk = QJsonDocument::fromJson(full.chunks.first()).object();
    const QJsonArray allPoints = allChunk.value(QStringLiteral("points")).toArray();
    QCOMPARE(allPoints.size(), 3);
    Scada::EncodedPointSnapshot exact;
    QVERIFY2(Scada::PointSnapshotEncoder::encode(
        identity, bindings, observations, 42, full.chunks.first().size(), &exact, &error),
        qPrintable(error));
    QCOMPARE(exact.chunks, full.chunks);
    QCOMPARE(exact.end, full.end);
    Scada::EncodedPointSnapshot oneByteLess;
    QVERIFY2(Scada::PointSnapshotEncoder::encode(
        identity, bindings, observations, 42, full.chunks.first().size() - 1,
        &oneByteLess, &error), qPrintable(error));
    QCOMPARE(oneByteLess.chunks.size(), 2);
    QJsonObject firstTwo = allChunk;
    firstTwo.insert(QStringLiteral("points"), QJsonArray{allPoints[0], allPoints[1]});
    QCOMPARE(oneByteLess.chunks.first(),
        QJsonDocument(firstTwo).toJson(QJsonDocument::Compact));
    allChunk.insert(QStringLiteral("points"), QJsonArray{allPoints.first()});
    const int onePointBytes = QJsonDocument(allChunk).toJson(QJsonDocument::Compact).size();
    const int maxBytes = (onePointBytes + int(full.chunks.first().size())) / 2;
    QVERIFY(maxBytes > full.cursor.size());
    Scada::EncodedPointSnapshot split;
    QVERIFY2(Scada::PointSnapshotEncoder::encode(
        identity, bindings, observations, 42, maxBytes, &split, &error),
        qPrintable(error));
    QVERIFY(split.chunks.size() > 1);
    QCOMPARE(QJsonDocument::fromJson(split.begin).object().value(
        QStringLiteral("pointCount")).toInt(), 3);
    QCOMPARE(QJsonDocument::fromJson(split.begin).object().value(
        QStringLiteral("chunkCount")).toInt(), split.chunks.size());
    QCOMPARE(QJsonDocument::fromJson(split.cursor).object().value(
        QStringLiteral("nextSequence")).toString(), QStringLiteral("42"));
    QCOMPARE(QJsonDocument::fromJson(split.cursor).object().value(
        QStringLiteral("sourceGenerations")).toArray().size(), 3);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    for (int index = 0; index < split.chunks.size(); ++index) {
        const QByteArray &chunk = split.chunks[index];
        QVERIFY(chunk.size() <= maxBytes);
        const QJsonObject object = QJsonDocument::fromJson(chunk).object();
        QCOMPARE(object.value(QStringLiteral("chunkIndex")).toInt(), index);
        for (const QJsonValue &point : object.value(QStringLiteral("points")).toArray())
            QVERIFY(!point.toObject().contains(QStringLiteral("sequence")));
        char prefix[8];
        const quint64 size = quint64(chunk.size());
        for (int i = 0; i < 8; ++i)
            prefix[i] = char((size >> (56 - 8 * i)) & 0xff);
        digest.addData(QByteArrayView(prefix, 8));
        digest.addData(chunk);
    }
    QCOMPARE(QJsonDocument::fromJson(split.end).object().value(
        QStringLiteral("chunksSha256")).toString(),
        QString::fromLatin1(digest.result().toHex()));
}

void RuntimeTests::extendedJournalRetainsMoreThan4096Updates()
{
    constexpr int count=5000;
    Scada::PointSnapshotIdentity identity{"project-a","node-1","instance-1","revision-4","stream-1","snapshot-1"};
    QHash<QString,PointBinding> bindings;QHash<QString,PointStoreEvent> latest;
    for(int i=1;i<=count;++i){const auto binding=streamBinding(i);bindings.insert(binding.pointId.value,binding);
        latest.insert(binding.pointId.value,streamEvent(binding,quint64(i),3,true));}
    Scada::PointStreamJournal journal(count,8*1024*1024);QString error;Scada::EncodedPointSnapshot snapshot;
    QVERIFY2(journal.begin(identity,bindings,count,&error),qPrintable(error));QVERIFY2(journal.seed(latest,&error),qPrintable(error));
    QHash<QString,quint64> frozenGenerations;
    QVERIFY2(journal.freezeSnapshot(4096,&snapshot,&error,true,&frozenGenerations),qPrintable(error));
    QCOMPARE(frozenGenerations.size(),count);
    for(int i=1;i<=count;++i)QVERIFY2(journal.observe(streamEvent(streamBinding(i),quint64(count+i),i==1?4:3,false),&error),qPrintable(error));
    QCOMPARE(frozenGenerations.value(streamBinding(1).id.value),quint64(3));
    QCOMPARE(journal.pendingCount(),count);QCOMPARE(journal.state(),Scada::PointStreamJournal::State::SnapshotReady);
    int delivered=0;
    while(journal.pendingCount()) {QByteArray payload;QVERIFY2(journal.previewBatch(1024*1024,&payload,&error),qPrintable(error));
        delivered+=QJsonDocument::fromJson(payload).object()["updates"].toArray().size();QVERIFY(journal.confirmBatch());}
    QCOMPARE(delivered,count);QCOMPARE(journal.pendingBytes(),qsizetype(0));
}

void RuntimeTests::compactPointSnapshotEncodesMoreThan4096()
{
    Scada::PointSnapshotIdentity identity{"project-a","node-1","instance-1","revision-4","stream-1","snapshot-1"};
    QHash<QString, PointBinding> bindings;QVector<PointStoreEvent> observations;
    for(int i=1;i<=5000;++i){auto binding=streamBinding(i);bindings.insert(binding.pointId.value,binding);observations.append(streamEvent(binding,quint64(i),3,true));}
    Scada::EncodedPointSnapshot snapshot;QString error;
    QVERIFY(!Scada::PointSnapshotEncoder::encode(identity,bindings,observations,42,4096,&snapshot,&error));
    QVERIFY2(Scada::PointSnapshotEncoder::encode(identity,bindings,observations,42,4096,&snapshot,&error,true),qPrintable(error));
    const auto cursor=QJsonDocument::fromJson(snapshot.cursor).object();
    QCOMPARE(cursor.value("schemaVersion").toInt(),2);QVERIFY(cursor.value("sourceGenerations").toArray().isEmpty());
    int count=0;for(const auto &chunk:snapshot.chunks){QVERIFY(chunk.size()<=4096);count+=QJsonDocument::fromJson(chunk).object().value("points").toArray().size();}
    QCOMPARE(count,5000);QVERIFY(snapshot.cursor.size()<=4096);
}

void RuntimeTests::compactPointSnapshotEndToEnd()
{
    namespace R=powercommscada::integration::forward_;
    Scada::PointSnapshotIdentity identity{"project-a","node-1","instance-1","revision-4","stream-1","snapshot-1"};
    QHash<QString,PointBinding> bindings;QHash<QString,PointStoreEvent> latest;
    QHash<QString,R::TrustedSnapshotBinding> trusted;
    const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_COMPACT_POINTS")==100000?100000:10000;
    for(int i=1;i<=count;++i){const auto binding=streamBinding(i);bindings.insert(binding.pointId.value,binding);
        latest.insert(binding.pointId.value,streamEvent(binding,quint64(i),3,true));
        trusted.insert(binding.pointId.value,{binding.id.value,binding.channelId.value,QStringLiteral("iec104"),QStringLiteral("singlePoint"),1});}
    Scada::EncodedPointSnapshot snapshot;QString error;Scada::PointStreamJournal journal;
    QVERIFY2(journal.begin(identity,bindings,count,&error),qPrintable(error));
    QVERIFY2(journal.seed(latest,&error),qPrintable(error));
    QVERIFY2(journal.freezeSnapshot(4096,&snapshot,&error,true),qPrintable(error));
    R::ForwardHello hello;hello.nodeId="node-1";hello.instanceId="instance-1";hello.machineIdentityId="machine-1";
    hello.mode=R::ForwardMode::Managed;hello.appliedConfigRevision="revision-4";
    hello.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","pointSnapshotCompactV2"};
    hello.maxBatchBytes=4096;hello.supportedValueKinds={"singlePoint"};hello.sourceProtocols={"iec104"};
    R::RegisteredForwardNode registration{"node-1","machine-1",true,true,{"project-a"}};
    R::ForwardSessionGuard session;QVERIFY(session.open(hello,u"machine-1",registration,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project-a","revision-4"}},7,{"pointSnapshotCompactV2"}));
    R::PointStreamReceiver receiver(trusted);
    QCOMPARE(receiver.receive(snapshot.begin,session,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
    for(const auto &chunk:snapshot.chunks)QCOMPARE(receiver.receive(chunk,session,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(snapshot.cursor,session,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(snapshot.end,session,&error),R::PointStreamReceiver::Outcome::SnapshotInstalled);
    const auto read=receiver.readSnapshot();QVERIFY(read);QCOMPARE(read->points.size(),count);QCOMPARE(read->sourceGenerations.size(),count);
    QCOMPARE(read->sourceGenerations.value(QStringLiteral("binding-%1").arg(count)),quint64(3));
}

void RuntimeTests::dependencyCoverageFirstValueAndRecoveryEndToEnd()
{
    namespace R = powercommscada::integration::forward_;
    namespace RT = powercommscada::realtime;
    const auto first = streamBinding(1), missing = streamBinding(2);
    auto other = streamBinding(3); other.channelId.value = "channel-other";
    QHash<QString, PointBinding> bindings{{first.pointId.value, first}, {missing.pointId.value, missing}, {other.pointId.value, other}};
    QHash<QString, R::TrustedSnapshotBinding> trusted;
    QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog;
    for (const auto &binding : bindings) {
        trusted.insert(binding.pointId.value, {binding.id.value, binding.channelId.value, "iec104", "singlePoint", 1});
        catalog.append({binding.pointId.value, binding.id.value, binding.channelId.value, "iec104", "singlePoint", 1});
    }
    Scada::PointSnapshotIdentity identity{"project-a", "node-1", "instance-1", "revision-4", "stream-1", "snapshot-1"};
    Scada::PointStreamJournal journal(8, 16384); QString error;
    QVERIFY(journal.begin(identity, bindings, 0));
    QVERIFY(journal.observe(streamEvent(first, 1, 3, true)));
    QVERIFY(journal.observe(streamEvent(other, 2, 3, true)));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY2(journal.freezeSnapshot(4096, &snapshot, &error, false, nullptr, false, &catalog), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(snapshot.begin).object()["schemaVersion"], QJsonValue(3));
    R::ForwardHello hello; hello.nodeId="node-1"; hello.instanceId="instance-1"; hello.machineIdentityId="machine-1";
    hello.mode=R::ForwardMode::Managed; hello.appliedConfigRevision="revision-4";
    hello.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","pointDependencyIsolationV1"};
    hello.maxBatchBytes=4096; hello.supportedValueKinds={"singlePoint"}; hello.sourceProtocols={"iec104"};
    R::RegisteredForwardNode registration{"node-1","machine-1",true,true,{"project-a"}};
    R::ForwardSessionGuard session;
    QVERIFY(session.open(hello,u"machine-1",registration,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project-a","revision-4"}},7,{"pointDependencyIsolationV1"}));
    R::PointStreamReceiver receiver(trusted);
    QCOMPARE(receiver.receive(snapshot.begin,session,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
    for(const auto &chunk:snapshot.chunks)QCOMPARE(receiver.receive(chunk,session,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(snapshot.cursor,session,&error),R::PointStreamReceiver::Outcome::AwaitingSnapshot);
    QCOMPARE(receiver.receive(snapshot.end,session,&error),R::PointStreamReceiver::Outcome::SnapshotInstalled);
    QVERIFY(!receiver.displayOnly());
    QCOMPARE(receiver.readView().pointCount(),2); QCOMPARE(receiver.readView().coveredPointCount(),3);
    QVERIFY(!receiver.readView().evidence(missing.pointId.value)->observation);
    QVERIFY(journal.observe(streamEvent(missing,3,3,true)));
    QByteArray frame; RT::PointEvidenceBatch evidence;
    quint64 lastSequence = 0;
    QVERIFY(journal.previewBatch(4096,&frame,&error,&lastSequence));
    QCOMPARE(lastSequence, quint64(1));
    QCOMPARE(receiver.receive(frame,session,&error,nullptr,&evidence),R::PointStreamReceiver::Outcome::EvidenceApplied);
    QCOMPARE(evidence.changes.size(),1); QCOMPARE(evidence.changes[0].kind,RT::PointEvidenceKind::Baseline);
    QVERIFY(journal.confirmBatch());
    QVERIFY(receiver.readView().evidence(missing.pointId.value)->available());
    QVERIFY(journal.invalidateScope(first.channelId.value,true));
    QVERIFY(journal.previewBatch(4096,&frame,&error,&lastSequence));
    QCOMPARE(lastSequence, quint64(2));
    QCOMPARE(receiver.receive(frame,session,&error,nullptr,&evidence),R::PointStreamReceiver::Outcome::EvidenceApplied);
    QVERIFY(journal.confirmBatch());
    QVERIFY(!receiver.readView().evidence(first.pointId.value)->available());
    QVERIFY(!receiver.readView().evidence(missing.pointId.value)->available());
    QVERIFY(receiver.readView().evidence(other.pointId.value)->available());
    const auto healthyBaseline=receiver.readView().evidence(other.pointId.value)->baselineSequence;
    QVERIFY(journal.observe(streamEvent(first,4,4,false)));
    QVERIFY(journal.observe(streamEvent(other,5,3,false)));
    QVERIFY(journal.previewBatch(4096,&frame,&error,&lastSequence));
    QCOMPARE(lastSequence, quint64(4));
    QCOMPARE(receiver.receive(frame,session,&error,nullptr,&evidence),R::PointStreamReceiver::Outcome::EvidenceApplied);
    QCOMPARE(evidence.changes[0].kind,RT::PointEvidenceKind::Baseline);
    QCOMPARE(evidence.changes[1].kind,RT::PointEvidenceKind::Observation);
    QVERIFY(journal.confirmBatch());
    QCOMPARE(receiver.readView().evidence(other.pointId.value)->baselineSequence,healthyBaseline);
    QCOMPARE(receiver.readView().identity().streamId,QString("stream-1"));
    QCOMPARE(receiver.readView().sessionEpoch(),7);
    // An unscoped source sequence gap retains the old whole-stream failure boundary.
    QVERIFY(!journal.observe(streamEvent(first,7,4,true)));
    QCOMPARE(journal.state(),Scada::PointStreamJournal::State::ResyncRequired);
    receiver.disconnect(); QVERIFY(!receiver.readView().evidence(other.pointId.value)->available());
    Scada::PointStreamJournal limited(1,16384);
    QVERIFY(limited.begin(identity,bindings,0));
    QVERIFY(limited.freezeSnapshot(4096,&snapshot,&error,false,nullptr,false,&catalog));
    QVERIFY(limited.invalidateScope(first.pointId.value,false));
    QVERIFY(!limited.invalidateScope(other.pointId.value,false));
    QCOMPARE(limited.state(),Scada::PointStreamJournal::State::ResyncRequired);
    QCOMPARE(limited.pendingCount(),0);
    Scada::PointStreamJournal bytesLimited(8,32);
    QVERIFY(bytesLimited.begin(identity,bindings,0));
    QVERIFY(bytesLimited.freezeSnapshot(4096,&snapshot,&error,false,nullptr,false,&catalog));
    QVERIFY(!bytesLimited.observe(streamEvent(first,1,3,true)));
    QCOMPARE(bytesLimited.state(),Scada::PointStreamJournal::State::ResyncRequired);
}

void RuntimeTests::subsetPointSnapshotEndToEnd_data()
{
    QTest::addColumn<bool>("compact");
    QTest::addColumn<bool>("displayOnly");
    QTest::newRow("v1") << false << false;
    QTest::newRow("v2") << true << false;
    QTest::newRow("display-v1") << false << true;
    QTest::newRow("display-v2") << true << true;
}

void RuntimeTests::subsetPointSnapshotEndToEnd()
{
    QFETCH(bool, compact);
    QFETCH(bool, displayOnly);
    namespace R = powercommscada::integration::forward_;
    const auto first = streamBinding(1), missing = streamBinding(2);
    QHash<QString, PointBinding> bindings{{first.pointId.value, first}, {missing.pointId.value, missing}};
    QHash<QString, R::TrustedSnapshotBinding> trusted;
    for (const auto &b : bindings)
        trusted.insert(b.pointId.value, {b.id.value, b.channelId.value, "iec104", "singlePoint", 1});
    Scada::PointSnapshotIdentity identity{"project-a", "node-1", "instance-1", "revision-4", "stream-1", "snapshot-1"};
    Scada::PointStreamJournal journal;
    QString error;
    QVERIFY(journal.begin(identity, bindings, 0, &error));
    QVERIFY(journal.observe(streamEvent(first, 1, 3, true), &error));
    Scada::EncodedPointSnapshot snapshot;
    QVERIFY(!journal.freezeSnapshot(4096, &snapshot, &error, compact));
    QVERIFY2(journal.freezeSnapshot(4096, &snapshot, &error, compact, nullptr, true), qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(snapshot.begin).object()["pointCount"].toInt(), 1);
    R::ForwardHello hello;
    hello.nodeId = "node-1"; hello.instanceId = "instance-1"; hello.machineIdentityId = "machine-1";
    hello.mode = R::ForwardMode::Managed; hello.appliedConfigRevision = "revision-4";
    hello.capabilities = {"pointUpdateBatch", "pointSnapshotCursor", "capabilityNegotiationV1", "pointSnapshotSubsetV1", "pointSnapshotCompactV2"};
    hello.maxBatchBytes = 4096; hello.supportedValueKinds = {"singlePoint"}; hello.sourceProtocols = {"iec104"};
    R::RegisteredForwardNode registration{"node-1", "machine-1", true, true, {"project-a"}};
    auto open = [&](R::ForwardSessionGuard &session, quint64 epoch, QSet<QString> caps) {
        if (compact) caps.insert("pointSnapshotCompactV2");
        return session.open(hello, u"machine-1", registration, {"pointUpdateBatch"}, {"singlePoint"}, {"iec104"},
                            {{"project-a", "revision-4"}}, epoch, caps);
    };
    R::ForwardSessionGuard legacy;
    QVERIFY(open(legacy, 7, {}));
    R::PointStreamReceiver oldPeer(trusted);
    QCOMPARE(oldPeer.receive(snapshot.begin, legacy), R::PointStreamReceiver::Outcome::Rejected);
    hello.capabilities.insert("alarmRecoveryAnchorV1");
    R::ForwardSessionGuard recoverySession;
    QVERIFY(open(recoverySession, 7, {"pointSnapshotSubsetV1", "alarmRecoveryAnchorV1"}));
    R::PointStreamReceiver recoveryPeer(trusted);
    QCOMPARE(recoveryPeer.receive(snapshot.begin, recoverySession), R::PointStreamReceiver::Outcome::Rejected);
    hello.capabilities.insert("pointDisplaySubsetV1");
    const QSet<QString> streamingCaps=displayOnly?QSet<QString>{"pointDisplaySubsetV1","alarmRecoveryAnchorV1"}:QSet<QString>{"pointSnapshotSubsetV1"};
    R::ForwardSessionGuard session;
    QVERIFY(open(session, 7, streamingCaps));
    auto partition = std::make_shared<powercommscada::realtime::PointPartitionStore>();
    R::PointStreamReceiver receiver(trusted, partition);
    auto install = [&](R::PointStreamReceiver &target, const R::ForwardSessionGuard &guard, const Scada::EncodedPointSnapshot &image) {
        QCOMPARE(target.receive(image.begin, guard, &error), R::PointStreamReceiver::Outcome::AwaitingSnapshot);
        for (const auto &chunk : image.chunks)
            QCOMPARE(target.receive(chunk, guard, &error), R::PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(target.receive(image.cursor, guard, &error), R::PointStreamReceiver::Outcome::AwaitingSnapshot);
        QCOMPARE(target.receive(image.end, guard, &error), R::PointStreamReceiver::Outcome::SnapshotInstalled);
    };
    install(receiver, session, snapshot);
    QCOMPARE(receiver.displayOnly(),displayOnly);
    if(displayOnly){QVERIFY(!partition->readView());QVERIFY(!receiver.readSnapshot());}
    QVERIFY(receiver.readView().point(first.pointId.value));
    QVERIFY(!receiver.readView().point(missing.pointId.value));
    QVERIFY(journal.observe(streamEvent(first, 2, 3, false), &error));
    QByteArray update;
    QVERIFY(journal.previewBatch(4096, &update, &error));
    QCOMPARE(receiver.receive(update, session, &error), R::PointStreamReceiver::Outcome::BatchApplied);
    QCOMPARE(std::get<bool>(receiver.readView().point(first.pointId.value)->value), false);
    QVERIFY(!journal.observe(streamEvent(missing, 3, 4, true), &error));
    QCOMPARE(error, QStringLiteral("SNAPSHOT_POINT_SET_EXPANDED"));
    receiver.disconnect();
    identity.streamId = "stream-2"; identity.snapshotId = "snapshot-2";
    QVERIFY(journal.begin(identity, bindings, 3, &error));
    QVERIFY(journal.seed({{first.pointId.value, streamEvent(first, 2, 3, false)},
                          {missing.pointId.value, streamEvent(missing, 3, 4, true)}}, &error));
    QVERIFY(journal.freezeSnapshot(4096, &snapshot, &error, compact, nullptr, true));
    R::ForwardSessionGuard recovered;
    QVERIFY(open(recovered, 8, streamingCaps));
    R::PointStreamReceiver next(trusted, partition);
    install(next, recovered, snapshot);
    QCOMPARE(next.readView().pointCount(), 2);
    QVERIFY(!next.displayOnly());QVERIFY(next.readSnapshot());
    QCOMPARE(std::get<bool>(next.readView().point(missing.pointId.value)->value), true);
}

void RuntimeTests::maximumPointSnapshotFitsAdvertisedBudget()
{
    const QString longestId(64, QLatin1Char('a'));
    Scada::PointSnapshotIdentity identity{
        longestId, longestId, longestId, longestId, longestId, longestId};
    QHash<QString, PointBinding> bindings;
    QVector<PointStoreEvent> observations;
    for (int i = 1; i <= 4096; ++i) {
        PointBinding binding = streamBinding(i);
        binding.id.value = binding.id.value.leftJustified(64, QLatin1Char('b'));
        binding.pointId.value = binding.pointId.value.leftJustified(64, QLatin1Char('p'));
        binding.channelId.value = longestId;
        bindings.insert(binding.pointId.value, binding);
        observations.append(streamEvent(binding, quint64(i),
            std::numeric_limits<quint64>::max(), true));
    }
    auto declaration = handshakeHello();
    declaration.maxBatchBytes = Scada::PointSnapshotEncoder::MaximumMessageBytes;
    QByteArray hello;
    QVERIFY(Scada::ForwardHandshakeCodec::encodeHello(declaration, &hello));
    QCOMPARE(QJsonDocument::fromJson(hello).object().value(
        QStringLiteral("maxBatchBytes")).toInt(), declaration.maxBatchBytes);
    Scada::EncodedPointSnapshot encoded;
    QString error;
    QVERIFY2(Scada::PointSnapshotEncoder::encode(identity, bindings, observations,
        std::numeric_limits<quint64>::max(), declaration.maxBatchBytes,
        &encoded, &error), qPrintable(error));
    QVERIFY(encoded.cursor.size() > 64 * 1024);
    QVERIFY(encoded.cursor.size() <= declaration.maxBatchBytes);
    QCOMPARE(QJsonDocument::fromJson(encoded.cursor).object().value(
        QStringLiteral("sourceGenerations")).toArray().size(), bindings.size());
    qsizetype points = 0;
    QCOMPARE(encoded.chunks.size(), 16);
    for (qsizetype index = 0; index < encoded.chunks.size(); ++index) {
        const QByteArray &chunk = encoded.chunks[index];
        QVERIFY(chunk.size() <= declaration.maxBatchBytes);
        const QJsonObject object = QJsonDocument::fromJson(chunk).object();
        QCOMPARE(object.value(QStringLiteral("chunkIndex")).toInteger(), index);
        const auto chunkPoints = object.value(QStringLiteral("points")).toArray();
        QCOMPARE(chunkPoints.size(), 256);
        points += chunkPoints.size();
    }
    QCOMPARE(points, bindings.size());
    const QByteArray unchangedCursor = encoded.cursor;
    QVERIFY(!Scada::PointSnapshotEncoder::encode(identity, bindings, observations,
        1, 64 * 1024, &encoded, &error));
    QCOMPARE(error, QStringLiteral("SNAPSHOT_BOUNDARY_TOO_LARGE"));
    QCOMPARE(encoded.cursor, unchangedCursor);
}

void RuntimeTests::managedPointStreamRecoversAfterSmallPeerBudget()
{
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("client")));
    ProjectModel model = project();
    for (int i = 1; i <= 96; ++i) {
        PointBinding binding = streamBinding(i);
        binding.channelId = {QStringLiteral("input")};
        PointDefinition point;
        point.id = binding.pointId;
        point.name = point.id.value;
        point.kind = PointKind::Status;
        point.valueType = ValueType::Boolean;
        model.points.append(point);
        model.bindings.append(binding);
    }
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(
        preparePayload(encoded.value()), &prepared));
    const QString snapshotPath = directory.filePath(QStringLiteral("applied.json"));
    QVERIFY(Scada::ManagedConfigSnapshotStore(snapshotPath).save(prepared));
    Scada::ManagedConfigService service(5000, snapshotPath);
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    QVERIFY(service.restore(QStringLiteral("node-1"),
                            std::make_shared<SimulatedFactory>()));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, 5000);
    for (const PointBinding &binding : model.bindings) {
        const auto event = streamEvent(binding, 1, 5, true);
        QVERIFY(service.runtime().pointStore()->update(event.current, event.propagation));
    }
    QTRY_COMPARE_WITH_TIMEOUT(service.pointSource()->latest().size(), 96, 5000);
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(
        directory.path(), QStringLiteral("localhost"), QStringLiteral("client")));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> serverSocket;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        serverSocket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    auto declaration = handshakeHello();
    declaration.appliedConfigRevision = QStringLiteral("revision-4");
    declaration.maxBatchBytes = Scada::PointSnapshotEncoder::MaximumMessageBytes;
    const auto tls = testTlsConfiguration(directory.path(), QStringLiteral("client"),
                                          QStringLiteral("localhost"));
    QJsonObject welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    welcome.insert(QStringLiteral("projects"), QJsonArray{QJsonObject{
        {QStringLiteral("projectId"), QStringLiteral("project-a")},
        {QStringLiteral("expectedConfigRevision"), QStringLiteral("revision-4")}}});
    Scada::ManagedScadaTlsClient first;
    QSignalSpy failed(&first, &Scada::ManagedScadaTlsClient::pointStreamFailed);
    QVERIFY(first.connectToScada(QStringLiteral("127.0.0.1"), server.serverPort(),
        QStringLiteral("localhost"), tls, declaration, &service));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray buffer;
    QVERIFY(!takeTlsFrame(serverSocket, &buffer).isEmpty());
    QTest::ignoreMessage(QtWarningMsg,
        "Managed point stream failed: SNAPSHOT_BOUNDARY_TOO_LARGE negotiatedMaxBatchBytes= 4096");
    serverSocket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
    QCOMPARE(failed.first().first().toString(), QStringLiteral("SNAPSHOT_BOUNDARY_TOO_LARGE"));
    QVERIFY(!first.isReady());
    QVERIFY(service.pointSource()->canStream());
    QCOMPARE(service.pointSource()->latest().size(), 96);
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Running);

    const auto latest = streamEvent(model.bindings.first(), 1, 5, false);
    QVERIFY(service.runtime().pointStore()->update(latest.current, latest.propagation));
    QTRY_COMPARE_WITH_TIMEOUT(service.pointSource()->lastStoreSequence(), quint64(97), 5000);
    serverSocket->deleteLater();
    serverSocket = nullptr;
    buffer.clear();
    Scada::ManagedScadaTlsClient second;
    QSignalSpy recoveredFailure(&second, &Scada::ManagedScadaTlsClient::pointStreamFailed);
    QVERIFY(second.connectToScada(QStringLiteral("127.0.0.1"), server.serverPort(),
        QStringLiteral("localhost"), tls, declaration, &service));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    const auto newHello = QJsonDocument::fromJson(takeTlsFrame(serverSocket, &buffer)).object();
    QVERIFY(newHello.value(QStringLiteral("capabilities")).toArray().contains(
        QStringLiteral("pointUpdateBatch")));
    welcome.insert(QStringLiteral("maxBatchBytes"), declaration.maxBatchBytes);
    serverSocket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    const auto begin = QJsonDocument::fromJson(takeTlsFrame(serverSocket, &buffer)).object();
    QCOMPARE(begin.value(QStringLiteral("pointCount")).toInt(), 96);
    QCOMPARE(begin.value(QStringLiteral("chunkCount")).toInt(), 1);
    const auto chunk = QJsonDocument::fromJson(takeTlsFrame(serverSocket, &buffer)).object();
    const auto points = chunk.value(QStringLiteral("points")).toArray();
    QCOMPARE(points.size(), 96);
    QCOMPARE(points.first().toObject().value(QStringLiteral("value")).toObject()
                 .value(QStringLiteral("value")), QJsonValue(false));
    const QByteArray cursor = takeTlsFrame(serverSocket, &buffer);
    QVERIFY(cursor.size() > 4096);
    QCOMPARE(QJsonDocument::fromJson(cursor).object().value(
        QStringLiteral("sourceGenerations")).toArray().size(), 96);
    QCOMPARE(QJsonDocument::fromJson(takeTlsFrame(serverSocket, &buffer)).object().value(
        QStringLiteral("messageType")), QJsonValue(QStringLiteral("EndPointSnapshot")));
    QVERIFY(second.isReady());
    QCOMPARE(recoveredFailure.size(), 0);
    second.disconnectFromScada();
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::managedPointStreamDoesNotWaitForMissingFirstValues_data()
{
    QTest::addColumn<bool>("displayOnly");
    QTest::newRow("forward-subset") << false;
    QTest::newRow("auxiliary-display-with-recovery") << true;
}

void RuntimeTests::managedPointStreamDoesNotWaitForMissingFirstValues()
{
    QFETCH(bool, displayOnly);
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(makeTestCertificate(directory.path(), "localhost"));
    QVERIFY(makeTestCertificate(directory.path(), "client"));
    auto model = project();
    for (int i = 1; i <= 2; ++i) {
        auto binding = streamBinding(i); binding.channelId = {"input"};
        PointDefinition point; point.id = binding.pointId; point.name = point.id.value;
        point.kind = PointKind::Status; point.valueType = ValueType::Boolean;
        model.points.append(point); model.bindings.append(binding);
    }
    const auto encoded = ProjectModelJsonCodec::encode(model); QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()), &prepared));
    const auto path = directory.filePath("applied.json");
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    Scada::ManagedConfigService service(5000, path);
    QSignalSpy restored(&service, &Scada::ManagedConfigService::restored);
    QVERIFY(service.restore(u"node-1", std::make_shared<SimulatedFactory>()));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, 5000);
    auto first = streamEvent(model.bindings[0], 1, 5, true);
    QVERIFY(service.runtime().pointStore()->update(first.current, first.propagation));
    QTRY_COMPARE(service.pointSource()->latest().size(), 1);
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(directory.path(), "localhost", "client"));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> socket;
    connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        socket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    auto hello = handshakeHello(); hello.appliedConfigRevision = "revision-4";
    const auto subsetCapability=displayOnly?QStringLiteral("pointDisplaySubsetV1"):QStringLiteral("pointSnapshotSubsetV1");
    hello.capabilities.unite({"capabilityNegotiationV1", subsetCapability});
    if(displayOnly) hello.capabilities.insert("alarmRecoveryAnchorV1");
    auto welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    welcome["projects"] = QJsonArray{QJsonObject{{"projectId", "project-a"}, {"expectedConfigRevision", "revision-4"}}};
    QJsonArray capabilities{"capabilityNegotiationV1",subsetCapability};
    if(displayOnly) capabilities.insert(0,"alarmRecoveryAnchorV1");
    welcome["negotiatedCapabilities"] = capabilities;
    Scada::ManagedScadaTlsClient client;
    QSignalSpy failures(&client, &Scada::ManagedScadaTlsClient::pointStreamFailed);
    QVERIFY(client.connectToScada("127.0.0.1", server.serverPort(), "localhost",
        testTlsConfiguration(directory.path(), "client", "localhost"), hello, &service));
    QTRY_VERIFY(socket);
    QByteArray buffer; QVERIFY(!takeTlsFrame(socket, &buffer).isEmpty());
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    const auto begin = QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object();
    QCOMPARE(begin["messageType"].toString(), QStringLiteral("BeginPointSnapshot"));
    QCOMPARE(begin["pointCount"].toInt(), 1);
    QCOMPARE(QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object()["points"].toArray().size(), 1);
    QCOMPARE(QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object()["messageType"].toString(), QStringLiteral("PointSnapshotCursor"));
    QCOMPARE(QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object()["messageType"].toString(), QStringLiteral("EndPointSnapshot"));
    QJsonObject ack{{"protocolVersion", "1"}, {"schemaVersion", 1}, {"messageType", "DataAck"},
        {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", hello.instanceId},
        {"configRevision", "revision-4"}, {"streamId", begin["streamId"]}, {"streamKind", "point"},
        {"sessionEpoch", "7"}, {"nextSequence", "1"}, {"level", "received"},
        {"checkpointId", QJsonValue::Null}, {"committedConsumers", QJsonArray{}}};
    socket->write(tlsFrame(QJsonDocument(ack).toJson(QJsonDocument::Compact)));
    first.current.value = false;
    QVERIFY(service.runtime().pointStore()->update(first.current, first.propagation));
    const auto update = QJsonDocument::fromJson(takeTlsFrame(socket, &buffer)).object();
    QCOMPARE(update["messageType"].toString(), QStringLiteral("PointUpdateBatch"));
    QCOMPARE(update["updates"].toArray().first().toObject()["value"].toObject()["value"].toBool(), false);
    const auto second = streamEvent(model.bindings[1], 2, 5, true);
    QTest::ignoreMessage(QtWarningMsg, "Managed point stream failed: SNAPSHOT_POINT_SET_EXPANDED negotiatedMaxBatchBytes= 4096");
    QVERIFY(service.runtime().pointStore()->update(second.current, second.propagation));
    QTRY_COMPARE(failures.size(), 1);
    QCOMPARE(failures[0][0].toString(), QStringLiteral("SNAPSHOT_POINT_SET_EXPANDED"));
    QVERIFY(service.pointSource()->canStream());
    QCOMPARE(service.pointSource()->latest().size(), 2);
    client.disconnectFromScada();
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::rejectsIncompletePointSnapshot()
{
    Scada::PointSnapshotIdentity identity{
        QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-4"),
        QStringLiteral("stream-1"), QStringLiteral("snapshot-1")};
    PointBinding binding;
    binding.id = {QStringLiteral("binding-1")};
    binding.pointId = {QStringLiteral("point-1")};
    binding.channelId = {QStringLiteral("channel-1")};
    binding.address = Iec104Address{1, 1};
    QHash<QString, PointBinding> bindings{{binding.pointId.value, binding}};
    Scada::EncodedPointSnapshot result;
    QString error;
    QVERIFY(!Scada::PointSnapshotEncoder::encode(
        identity, bindings, {}, 1, 4096, &result, &error));
    QCOMPARE(error, QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE"));
    PointBinding second = binding;
    second.id = {QStringLiteral("binding-2")};
    second.pointId = {QStringLiteral("point-2")};
    bindings.insert(second.pointId.value, second);
    PointStoreEvent firstEvent;
    firstEvent.current.pointId = binding.pointId;
    firstEvent.current.value = true;
    firstEvent.current.quality.protocolRawCode = QByteArray(1, char(0));
    firstEvent.current.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
    firstEvent.propagation.originBindingId = binding.id;
    firstEvent.propagation.originChannelId = binding.channelId;
    firstEvent.propagation.originGeneration = 1;
    QVERIFY(!Scada::PointSnapshotEncoder::encode(
        identity, bindings, {firstEvent, firstEvent}, 1, 4096,
        &result, &error));
    QCOMPARE(error, QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE"));
    QVERIFY(Scada::PointSnapshotEncoder::encode(
        identity, {}, {}, 1, 4096, &result, &error));
    QVERIFY(result.chunks.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(result.begin).object().value(
        QStringLiteral("pointCount")).toInt(), 0);
    QCOMPARE(QJsonDocument::fromJson(result.cursor).object().value(
        QStringLiteral("sourceGenerations")).toArray().size(), 0);
}

void RuntimeTests::projectsCountersWithBcrWithoutQdsCoercion()
{
    PointBinding binding;binding.id={"counter-input"};binding.pointId={"counter-1"};binding.channelId={"counter-channel"};
    PointStoreEvent event;event.current.pointId=binding.pointId;
    event.current.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();
    event.propagation.originBindingId=binding.id;event.propagation.originChannelId=binding.channelId;event.propagation.originGeneration=1;
    QJsonObject update;QString error;
    for(int typeId:{15,37}){
        binding.address=Iec104Address{101,quint8(typeId)};
        if(typeId==37){Timestamp source;source.absoluteUtc=event.current.receiveTimestamp.absoluteUtc.addMSecs(-2000);source.precisionBits=10;event.current.sourceTimestamp=source;}
        for(qint64 value:{qint64(-2147483648LL),qint64(0),qint64(16777217),qint64(2147483647)}){
            event.current.value=value;
            for(int bits=0;bits<256;++bits){
                event.current.quality={};event.current.quality.validity=bits&128?Validity::Bad:Validity::Good;
                event.current.quality.protocolRawCode=QByteArray(1,char(bits));
                QVERIFY2(Scada::PointObservationProjector::projectIec104Update(event,binding,1,&update,&error),qPrintable(error));
                QCOMPARE(update["value"].toObject()["kind"].toString(),QString("int64"));
                QCOMPARE(update["value"].toObject()["value"].toString(),QString::number(value));
                const auto quality=update["quality"].toObject();
                QCOMPARE(quality["raw"].toObject()["protocol"].toString(),QString("iec104-bcr"));
                QCOMPARE(quality["raw"].toObject()["bits"].toString(),QString::number(bits));
                QCOMPARE(quality["freshness"].toString(),QString("fresh"));QVERIFY(!quality["substituted"].toBool());
                QCOMPARE(update["sourceTime"].isNull(),typeId==15);
            }
        }
        event.current.value=16777217.0;QVERIFY(!Scada::PointObservationProjector::projectIec104Update(event,binding,1,&update,&error));
        event.current.value=qint64(2147483648LL);QVERIFY(!Scada::PointObservationProjector::projectIec104Update(event,binding,1,&update,&error));
        event.current.value=qint64(1);event.current.quality.substituted=true;
        QVERIFY(!Scada::PointObservationProjector::projectIec104Update(event,binding,1,&update,&error));
        event.current.quality.substituted=false;
        if(typeId==37)event.current.sourceTimestamp.reset();
        else{Timestamp source;source.absoluteUtc=event.current.receiveTimestamp.absoluteUtc;source.precisionBits=10;event.current.sourceTimestamp=source;}
        QVERIFY(!Scada::PointObservationProjector::projectIec104Update(event,binding,1,&update,&error));
        event.current.eventKind=PointEventKind::SequenceOfEvents;
        QVERIFY(!Scada::PointObservationProjector::projectIec104Soe(event,binding,u"event-1",u"revision-1",1,&update,&error));
        event.current.eventKind=PointEventKind::CurrentValue;event.current.sourceTimestamp.reset();
    }
    binding.address=Iec104Address{101,16};
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(event,binding,1,&update,&error));
}

void RuntimeTests::projectsTypedIec104ObservationWithoutLosingOriginOrTime()
{
    PointBinding binding;
    binding.id = {QStringLiteral("binding-1")};
    binding.pointId = {QStringLiteral("point-1")};
    binding.channelId = {QStringLiteral("channel-1")};
    binding.address = Iec104Address{12, 31};
    PointStoreEvent event;
    event.current.pointId = binding.pointId;
    event.current.value = qint64(2);
    event.current.quality.validity = Validity::Suspect;
    event.current.quality.oldData = true;
    event.current.quality.test = true;
    event.current.quality.protocolRawCode = QByteArray(1, char(0x40));
    event.current.receiveTimestamp.absoluteUtc =
        QDateTime::fromMSecsSinceEpoch(-1, QTimeZone::UTC);
    Timestamp source;
    source.absoluteUtc = QDateTime::fromMSecsSinceEpoch(1720000000123, QTimeZone::UTC);
    source.precisionBits = 10;
    source.quality.clockNotSynchronized = true;
    event.current.sourceTimestamp = source;
    event.propagation.originBindingId = binding.id;
    event.propagation.originChannelId = binding.channelId;
    event.propagation.originGeneration = std::numeric_limits<quint64>::max();
    event.sequence = 7; // Store sequence is intentionally distinct from stream sequence.

    QJsonObject update;
    QString error;
    QVERIFY2(Scada::PointObservationProjector::projectIec104Update(
        event, binding, 9007199254740993ULL, &update, &error), qPrintable(error));
    QCOMPARE(update.value(QStringLiteral("sequence")).toString(),
             QStringLiteral("9007199254740993"));
    QCOMPARE(update.value(QStringLiteral("sourceGeneration")).toString(),
             QStringLiteral("18446744073709551615"));
    QCOMPARE(update.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("kind")).toString(), QStringLiteral("doublePoint"));
    QCOMPARE(update.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("value")).toString(), QStringLiteral("on"));
    const QJsonObject quality = update.value(QStringLiteral("quality")).toObject();
    QCOMPARE(quality.value(QStringLiteral("freshness")).toString(),
             QStringLiteral("stale"));
    QCOMPARE(quality.value(QStringLiteral("raw")).toObject().value(
        QStringLiteral("bits")).toString(), QStringLiteral("64"));
    const QJsonObject received = update.value(QStringLiteral("receivedTime")).toObject();
    QCOMPARE(received.value(QStringLiteral("seconds")).toString(),
             QStringLiteral("-1"));
    QCOMPARE(received.value(QStringLiteral("nanos")).toInt(), 999000000);
    const QJsonObject sourceTime = update.value(QStringLiteral("sourceTime")).toObject();
    QCOMPARE(sourceTime.value(QStringLiteral("nanos")).toInt(), 123000000);
    QCOMPARE(sourceTime.value(QStringLiteral("trust")).toString(),
             QStringLiteral("untrusted"));

    binding.address = Iec104Address{12, 1};
    event.current.value = true;
    event.current.sourceTimestamp.reset();
    QVERIFY(Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(update.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("kind")).toString(), QStringLiteral("singlePoint"));
    QVERIFY(update.value(QStringLiteral("sourceTime")).isNull());

    binding.address = Iec104Address{12, 11};
    event.current.value = std::numeric_limits<qint64>::max();
    QVERIFY(Scada::PointObservationProjector::projectIec104Update(
        event, binding, 2, &update, &error));
    QCOMPARE(update.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("value")).toString(), QStringLiteral("9223372036854775807"));

    binding.address = Iec104Address{12, 36};
    event.current.value = 12.5;
    QVERIFY(Scada::PointObservationProjector::projectIec104Update(
        event, binding, 3, &update, &error));
    QCOMPARE(update.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("value")).toDouble(), 12.5);
}

void RuntimeTests::projectsIec104SoeWithoutInventingNativeIdentity()
{
    PointBinding binding = streamBinding(1);
    binding.address = Iec104Address{1001, 31};
    PointStoreEvent soe = streamEvent(binding, 8, 4, true);
    soe.current.eventKind = PointEventKind::SequenceOfEvents;
    soe.current.value = qint64(2);
    soe.current.receiveTimestamp.absoluteUtc =
        QDateTime::fromMSecsSinceEpoch(1720000000456, QTimeZone::UTC);
    Timestamp source;
    source.absoluteUtc =
        QDateTime::fromMSecsSinceEpoch(1720000000123, QTimeZone::UTC);
    source.precisionBits = 10;
    source.quality.clockNotSynchronized = true;
    soe.current.sourceTimestamp = source;
    QJsonObject projected;
    QString error;
    QVERIFY2(Scada::PointObservationProjector::projectIec104Soe(
        soe, binding, u"event-stable-8", u"revision-4",
        9007199254740993ULL, &projected, &error), qPrintable(error));
    QCOMPARE(projected.size(), 15);
    QCOMPARE(projected.value(QStringLiteral("eventKind")),
             QJsonValue(QStringLiteral("pointTransition")));
    QCOMPARE(projected.value(QStringLiteral("eventId")),
             QJsonValue(QStringLiteral("event-stable-8")));
    QCOMPARE(projected.value(QStringLiteral("sequence")),
             QJsonValue(QStringLiteral("9007199254740993")));
    QCOMPARE(projected.value(QStringLiteral("sourceGeneration")),
             QJsonValue(QStringLiteral("4")));
    QCOMPARE(projected.value(QStringLiteral("effectiveConfigRevision")),
             QJsonValue(QStringLiteral("revision-4")));
    QCOMPARE(projected.value(QStringLiteral("origin")),
             QJsonValue(QStringLiteral("live")));
    QVERIFY(projected.value(QStringLiteral("sourceEventId")).isNull());
    QVERIFY(projected.value(QStringLiteral("sourceSequence")).isNull());
    QCOMPARE(projected.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("kind")), QJsonValue(QStringLiteral("doublePoint")));
    QCOMPARE(projected.value(QStringLiteral("value")).toObject().value(
        QStringLiteral("value")), QJsonValue(QStringLiteral("on")));
    QCOMPARE(projected.value(QStringLiteral("quality")).toObject().value(
        QStringLiteral("raw")).toObject().value(QStringLiteral("bits")),
        QJsonValue(QStringLiteral("0")));
    QCOMPARE(projected.value(QStringLiteral("sourceTime")).toObject().value(
        QStringLiteral("nanos")), QJsonValue(123000000));
    QCOMPARE(projected.value(QStringLiteral("sourceTime")).toObject().value(
        QStringLiteral("trust")), QJsonValue(QStringLiteral("untrusted")));
    QCOMPARE(projected.value(QStringLiteral("receivedTime")).toObject().value(
        QStringLiteral("nanos")), QJsonValue(456000000));

    QVERIFY(!Scada::PointObservationProjector::projectIec104Soe(
        soe, binding, u"bad event id", u"revision-4", 1,
        &projected, &error));
    QCOMPARE(error, QStringLiteral("IEC104_SOE_CONTEXT_INVALID"));
    soe.current.quality.inconsistent = true;
    QVERIFY(!Scada::PointObservationProjector::projectIec104Soe(
        soe, binding, u"event-stable-8", u"revision-4", 1,
        &projected, &error));
    QCOMPARE(error, QStringLiteral("IEC104_QUALITY_UNREPRESENTABLE"));
    soe.current.quality.inconsistent = false;
    soe.current.eventKind = PointEventKind::CurrentValue;
    QVERIFY(!Scada::PointObservationProjector::projectIec104Soe(
        soe, binding, u"event-stable-8", u"revision-4", 1,
        &projected, &error));
    QCOMPARE(error, QStringLiteral("IEC104_SOE_CONTEXT_INVALID"));
}

void RuntimeTests::encodesBoundedSoeEventBatchWithStableOrder()
{
    Scada::SoeEventBatchIdentity identity{
        QStringLiteral("project-1"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-current"),
        QStringLiteral("event-stream-1")};
    PointBinding binding = streamBinding(1);
    binding.address = Iec104Address{1001, 31};
    PointStoreEvent first = streamEvent(binding, 8, 4, true);
    first.current.eventKind = PointEventKind::SequenceOfEvents;
    first.current.value = qint64(2);
    PointStoreEvent second = first;
    second.sequence = 9;
    second.current.value = qint64(1);
    const Scada::SoeEventInput one{
        first, binding, QStringLiteral("stable-8"),
        QStringLiteral("revision-old"), 9007199254740993ULL};
    const Scada::SoeEventInput two{
        second, binding, QStringLiteral("stable-9"),
        QStringLiteral("revision-current"), 9007199254740994ULL};
    QByteArray encoded;
    QString error;
    QVERIFY2(Scada::SoeEventBatchEncoder::encode(
        identity, {one, two}, 4096, &encoded, &error), qPrintable(error));
    const QJsonObject batch = QJsonDocument::fromJson(encoded).object();
    QCOMPARE(batch.size(), 9);
    QCOMPARE(batch.value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("EventBatch")));
    QCOMPARE(batch.value(QStringLiteral("configRevision")),
             QJsonValue(QStringLiteral("revision-current")));
    const QJsonArray events = batch.value(QStringLiteral("events")).toArray();
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(0).toObject().value(QStringLiteral("eventId")),
             QJsonValue(QStringLiteral("stable-8")));
    QCOMPARE(events.at(0).toObject().value(QStringLiteral("sequence")),
             QJsonValue(QStringLiteral("9007199254740993")));
    QCOMPARE(events.at(0).toObject().value(
        QStringLiteral("effectiveConfigRevision")),
        QJsonValue(QStringLiteral("revision-old")));
    QCOMPARE(events.at(1).toObject().value(QStringLiteral("sequence")),
             QJsonValue(QStringLiteral("9007199254740994")));
    QCOMPARE(events.at(1).toObject().value(QStringLiteral("value"))
                 .toObject().value(QStringLiteral("value")),
             QJsonValue(QStringLiteral("off")));

    const QByteArray unchanged = encoded;
    QVERIFY(!Scada::SoeEventBatchEncoder::encode(
        identity, {one, one}, 4096, &encoded, &error));
    QCOMPARE(error, QStringLiteral("EVENT_BATCH_ORDER_INVALID"));
    QCOMPARE(encoded, unchanged);
    Scada::SoeEventInput skipped = two;
    skipped.sequence = one.sequence + 2;
    QVERIFY(!Scada::SoeEventBatchEncoder::encode(
        identity, {one, skipped}, 4096, &encoded, &error));
    QCOMPARE(error, QStringLiteral("EVENT_BATCH_ORDER_INVALID"));
    Scada::SoeEventInput backwards = two;
    backwards.sequence = one.sequence - 1;
    QVERIFY(!Scada::SoeEventBatchEncoder::encode(
        identity, {one, backwards}, 4096, &encoded, &error));
    QCOMPARE(error, QStringLiteral("EVENT_BATCH_ORDER_INVALID"));
    QVERIFY(!Scada::SoeEventBatchEncoder::encode(
        identity, {one}, 100, &encoded, &error));
    QCOMPARE(error, QStringLiteral("EVENT_BATCH_TOO_LARGE"));
    QCOMPARE(encoded, unchanged);
}

void RuntimeTests::rejectsAmbiguousIec104Observation()
{
    PointBinding binding;
    binding.id = {QStringLiteral("binding-1")};
    binding.pointId = {QStringLiteral("point-1")};
    binding.channelId = {QStringLiteral("channel-1")};
    binding.address = Iec104Address{12, 31};
    PointStoreEvent event;
    event.current.pointId = binding.pointId;
    event.current.value = qint64(2);
    event.current.quality.protocolRawCode = QByteArray(1, char(0));
    event.current.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
    event.propagation.originBindingId = binding.id;
    event.propagation.originChannelId = binding.channelId;
    event.propagation.originGeneration = 1;
    QJsonObject update;
    QString error;
    event.current.eventKind = PointEventKind::SequenceOfEvents;
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("SOE_REQUIRES_EVENT_STREAM"));
    event.current.eventKind = PointEventKind::CurrentValue;
    event.propagation.originBindingId = {QStringLiteral("other")};
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("SOURCE_BINDING_MISMATCH"));
    event.propagation.originBindingId = binding.id;
    Timestamp source;
    source.kind = TimestampKind::TimeOfDay;
    source.time = QTime(12, 30);
    event.current.sourceTimestamp = source;
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("SOURCE_TIME_UNRESOLVED"));
    event.current.sourceTimestamp.reset();
    event.current.quality.inconsistent = true;
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("IEC104_QUALITY_UNREPRESENTABLE"));
    event.current.quality.inconsistent = false;
    event.current.quality.oldData = true;
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("IEC104_QUALITY_RAW_MISMATCH"));
    event.current.quality.oldData = false;
    event.current.value = qint64(4);
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("IEC104_DOUBLE_POINT_OUT_OF_RANGE"));
    binding.address = Iec104Address{12, 36};
    event.current.value = std::numeric_limits<double>::quiet_NaN();
    QVERIFY(!Scada::PointObservationProjector::projectIec104Update(
        event, binding, 1, &update, &error));
    QCOMPARE(error, QStringLiteral("IEC104_REAL_TYPE_MISMATCH"));
}

void RuntimeTests::derivedInputReachesRealUdpAndExpiredLeaseNeverReopens()
{
    QUdpSocket peer;QVERIFY(peer.bind(QHostAddress(QHostAddress::LocalHost),quint16(0)));
    ProjectModel native;PointDefinition source;source.id={"calculated"};source.name="calculated";source.kind=PointKind::Measurement;source.valueType=ValueType::Real;auto target=source;target.id={"scaled"};native.points={source,target};
    ChannelDefinition channel;channel.id={"udp-out"};channel.name="udp";channel.protocol=ProtocolKind::Udp;channel.role=ChannelRole::Sender;channel.qualityLossPolicy=QualityLossPolicy::Reject;UdpSenderConfig config;config.remoteAddress="127.0.0.1";config.remotePort=peer.localPort();config.localAddress="127.0.0.1";config.localPort=0;config.payloadProfileId="powercomm.point.v1";channel.config=config;native.channels={channel};
    native.bindings={{{"output-binding"},{"scaled"},channel.id,BindingMode::DataOutput,UdpPointAddress{"derived"},true}};native.mappingGroups={{{"derived-group"},"derived",true}};native.mappings={{{"scale"},{"calculated"},{"scaled"},MappingOperation::ScaleOffset,2.0,1.0,true,{"derived-group"}}};
    ForwardRule rule;rule.id={"derived-output"};rule.targetChannelId=channel.id;rule.mappingGroupId={"derived-group"};rule.sendPolicy.mode=ForwardSendMode::ChangeOrPeriodic;rule.sendPolicy.intervalMs=100;rule.filter.qualities={Validity::Good};
    ProjectModel rules;rules.forwardRules={rule};const auto rulesJson=ProjectModelJsonCodec::encode(rules);QVERIFY(rulesJson);const auto encoded=ProjectModelJsonCodec::encode(native);QVERIFY(encoded);auto model=QJsonDocument::fromJson(encoded.value()).object();
    QJsonObject route{{"routeId","route-1"},{"pointId","calculated"},{"definitionSha256",QString(64,'a')},{"outputs",QJsonDocument::fromJson(rulesJson.value()).object()["forwardRules"]}};
    model["scadaDerivedInputs"]=QJsonObject{{"schemaVersion",1},{"routes",QJsonArray{route}}};
    // A derived model cannot bypass either side of capability negotiation or
    // omit the mandatory capability from the publication envelope.
    for(int mode=0;mode<8;++mode){
        auto request=QJsonDocument::fromJson(preparePayload(QJsonDocument(model).toJson(QJsonDocument::Compact))).object();
        if(mode&1)request["requiredCapabilities"]=QJsonArray{"derivedPointInputV1"};
        auto welcome=configWelcome();if(mode&2)welcome.negotiatedCapabilities.insert("derivedPointInputV1");
        QSet<QString> supported;if(mode&4)supported.insert("derivedPointInputV1");
        Scada::ManagedConfigService candidate;QByteArray receipt;
        QVERIFY(candidate.prepare(QJsonDocument(request).toJson(QJsonDocument::Compact),welcome,&receipt,{},supported));
        const auto response=QJsonDocument::fromJson(receipt).object();
        if(mode==7){QCOMPARE(response["phase"],QJsonValue("prepared"));QCOMPARE(candidate.runtime().state(),ProjectRuntimeState::Ready);}
        else{QCOMPARE(response["errorCode"],QJsonValue("UNSUPPORTED_OPERATION"));QCOMPARE(candidate.runtime().state(),ProjectRuntimeState::Empty);}
    }
    ForwardRuntimeHost host;QVERIFY(host.externalInputsAvailable());const auto loaded=host.load(QJsonDocument(model).toJson(QJsonDocument::Compact));QVERIFY2(loaded,loaded?qPrintable(QString{}):qPrintable(loaded.error().message));QVERIFY(host.runtime().project().forwardRules.isEmpty());QVERIFY(host.start());QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Running);
    auto input=QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DerivedPointInput"},{"projectId","p"},{"nodeId","n"},{"instanceId","i"},{"sessionEpoch","1"},{"configRevision","r"},{"routeId","route-1"},{"pointId","calculated"},{"executionId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"sequence","1"},{"leaseMillis",200},{"definitionSha256",QString(64,'a')},{"calculationExecutionId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"calculationSequence","1"},{"value",QJsonObject{{"kind","float64"},{"value",3.0}}},{"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"receivedTime",PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc())}};
    QVERIFY(PowerComm::ForwardWire::validDerivedPointInput(input));auto malformed=input;malformed["sourceTime"]=PowerComm::ForwardWire::instant(QDateTime::currentDateTimeUtc());QVERIFY(!PowerComm::ForwardWire::validDerivedPointInput(malformed));malformed=input;malformed["leaseMillis"]=5001;QVERIFY(!PowerComm::ForwardWire::validDerivedPointInput(malformed));malformed=input;malformed["extra"]=true;QVERIFY(!PowerComm::ForwardWire::validDerivedPointInput(malformed));
    auto result=host.acceptDerivedInput(input);QVERIFY(PowerComm::ForwardWire::validDerivedPointInputResult(result));QCOMPARE(result["status"],QJsonValue("accepted"));QTRY_VERIFY(peer.hasPendingDatagrams());const auto decoded=UdpPayloadCodec::decode(peer.receiveDatagram().data());QVERIFY(decoded);QCOMPARE(std::get<double>(decoded.value().value),7.0);QVERIFY(!decoded.value().sourceTimestamp);
    QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("rejected"));QTest::qWait(120);input["sequence"]="2";QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("accepted"));QTest::qWait(120);input["sequence"]="3";QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("accepted"));
    QTest::qSleep(240);input["sequence"]="4";QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("rejected"));QTRY_VERIFY(host.runtime().pointStore()->value({"scaled"})->quality.oldData);while(peer.hasPendingDatagrams())peer.receiveDatagram();QTest::qWait(220);QVERIFY(!peer.hasPendingDatagrams());
    input["executionId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);input["sequence"]="1";QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("accepted"));QTRY_VERIFY(peer.hasPendingDatagrams());while(peer.hasPendingDatagrams())peer.receiveDatagram();host.invalidateDerivedInputs();input["sequence"]="2";QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("rejected"));QTest::qWait(220);QVERIFY(!peer.hasPendingDatagrams());
    input["executionId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);input["sequence"]="1";input["value"]=QJsonValue::Null;QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("invalidated"));input["value"]=QJsonObject{{"kind","float64"},{"value",4.0}};input["sequence"]="2";QCOMPARE(host.acceptDerivedInput(input)["status"],QJsonValue("rejected"));QVERIFY(host.stop());QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Stopped);

    // Restore the same genuine output-only model through the managed service.
    // No input binding, fake snapshot or raw control/recovery identity appears.
    QTemporaryDir directory;QVERIFY(directory.isValid());Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(QJsonDocument(model).toJson(QJsonDocument::Compact)),&prepared));
    const auto path=directory.filePath("derived-applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    Scada::ManagedConfigService managed(5000,path);QSignalSpy restored(&managed,&Scada::ManagedConfigService::restored);
    QVERIFY(managed.restore(u"node-1"));QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,5000);QVERIFY(restored[0][0].toBool());
    QVERIFY(!managed.pointSource()->canStream());QVERIFY(managed.pointSource()->bindings().isEmpty());QVERIFY(!managed.canRecoveryAnchor());QVERIFY(managed.derivedInputsAvailable());
    while(peer.hasPendingDatagrams())peer.receiveDatagram();input["executionId"]=QUuid::createUuid().toString(QUuid::WithoutBraces);input["sequence"]="1";
    QCOMPARE(managed.acceptDerivedInput(input)["status"],QJsonValue("accepted"));QTRY_VERIFY(peer.hasPendingDatagrams());const auto restoredOutput=UdpPayloadCodec::decode(peer.receiveDatagram().data());QVERIFY(restoredOutput);QCOMPARE(std::get<double>(restoredOutput.value().value),9.0);
    managed.revokeSession();input["sequence"]="2";QCOMPARE(managed.acceptDerivedInput(input)["status"],QJsonValue("rejected"));
    QVERIFY(managed.runtime().stop());QTRY_COMPARE(managed.runtime().state(),ProjectRuntimeState::Stopped);
}

void RuntimeTests::rejectsMalformedAndUnsupportedModels()
{
    ForwardRuntimeHost host;
    QVERIFY(!host.load(QByteArrayLiteral("not json")));
    QCOMPARE(host.runtime().state(), ProjectRuntimeState::Empty);
    const QByteArray oldVersion = QByteArrayLiteral("{\"schemaVersion\":5}");
    QVERIFY(!host.load(oldVersion));
    QCOMPARE(host.runtime().state(), ProjectRuntimeState::Empty);
    QVERIFY(host.load(encodedProject(), std::make_shared<SimulatedFactory>()));
    QCOMPARE(host.runtime().state(), ProjectRuntimeState::Ready);
}

void RuntimeTests::startsAndStopsSimulatedRuntime()
{
    const auto oldBatch=qgetenv("POWERCOMM_IEC104_BATCH_OUTPUT");qputenv("POWERCOMM_IEC104_BATCH_OUTPUT","1");
    const auto restoreBatch=qScopeGuard([oldBatch]{if(oldBatch.isNull())qunsetenv("POWERCOMM_IEC104_BATCH_OUTPUT");else qputenv("POWERCOMM_IEC104_BATCH_OUTPUT",oldBatch);});
    ForwardRuntimeHost host;
    QVERIFY(host.load(encodedProject(), std::make_shared<SimulatedFactory>()));
    QSignalSpy states(&host.runtime(), &ProjectRuntime::stateChanged);
    QVERIFY(host.start());
    QTRY_COMPARE_WITH_TIMEOUT(host.runtime().state(), ProjectRuntimeState::Running, 2000);
#if defined(POWERCOMM_APP_PUBLISH_BATCH_V1)
    QVERIFY(!host.runtime().channelManager()->outputStatistics(host.runtime().project().channels.first().id).isEmpty());
#endif
    // Local batch aggregates must never expand the strict center/node wire row.
    QVERIFY(PowerComm::ForwardWire::runtimeStatistics(host.runtimeStatistics()));
    QVERIFY(host.stop());
    QTRY_COMPARE_WITH_TIMEOUT(host.runtime().state(), ProjectRuntimeState::Stopped, 2000);
    QVERIFY(host.stop());
    QVERIFY(states.size() >= 3);
}

void RuntimeTests::commandLineValidatesWithoutStarting()
{
    QTemporaryFile file;
    QVERIFY(file.open());
    const auto bytes = encodedProject();
    QVERIFY(!bytes.isEmpty());
    QCOMPARE(file.write(bytes), bytes.size());
    QVERIFY(file.flush());
    QProcess process;
    process.start(QStringLiteral(FORWARDER_EXECUTABLE),
                  {QStringLiteral("--project"), file.fileName(),
                   QStringLiteral("--validate-only")});
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitCode(), 0);
    QVERIFY(process.readAllStandardError().contains("validated"));
    process.start(QStringLiteral(FORWARDER_EXECUTABLE), {});
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitCode(), 2);
}

void RuntimeTests::processRunsAndStopsOnTerminate()
{
#ifdef Q_OS_UNIX
    QTcpServer portProbe;
    QVERIFY(portProbe.listen(QHostAddress::LocalHost, 0));
    const quint16 port = portProbe.serverPort();
    portProbe.close();
    auto model = project();
    model.channels[0].role = ChannelRole::Server;
    Iec104ServerConfig config;
    config.listenAddress = QStringLiteral("127.0.0.1");
    config.port = port;
    model.channels[0].config = config;
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    QTemporaryFile file;
    QVERIFY(file.open());
    QCOMPARE(file.write(encoded.value()), encoded.value().size());
    QVERIFY(file.flush());

    QProcess process;
    process.start(QStringLiteral(FORWARDER_EXECUTABLE),
                  {QStringLiteral("--project"), file.fileName()});
    QVERIFY(process.waitForStarted(5000));
    QByteArray output;
    for (int i = 0; i < 50 && !output.contains("Project runtime running"); ++i) {
        process.waitForReadyRead(100);
        output += process.readAllStandardError();
    }
    QVERIFY2(output.contains("Project runtime running"), output.constData());
    process.terminate();
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
#endif
}

void RuntimeTests::handshakeMatchesScadaContractExamples()
{
#ifdef SCADA_FORWARD_CONTRACT_DIR
    QFile helloFile(QStringLiteral(SCADA_FORWARD_CONTRACT_DIR "/examples/forward-hello.json"));
    QFile welcomeFile(QStringLiteral(SCADA_FORWARD_CONTRACT_DIR "/examples/forward-welcome.json"));
    QVERIFY(helloFile.open(QIODevice::ReadOnly));
    QVERIFY(welcomeFile.open(QIODevice::ReadOnly));
    QByteArray payload;
    const auto hello = handshakeHello();
    QVERIFY(Scada::ForwardHandshakeCodec::encodeHello(hello, &payload));
    QCOMPARE(QJsonDocument::fromJson(payload), QJsonDocument::fromJson(helloFile.readAll()));
    Scada::ForwardWelcome welcome;
    QVERIFY(Scada::ForwardHandshakeCodec::decodeWelcome(welcomeFile.readAll(), &welcome));
    QVERIFY(Scada::ForwardHandshakeCodec::matchesHello(hello, welcome));
    QCOMPARE(welcome.sessionEpoch, quint64{7});
    QCOMPARE(welcome.expectedConfigRevisions.value(QStringLiteral("project-a")),
             QStringLiteral("revision-4"));
    QVERIFY(welcome.expectedConfigRevisions.value(QStringLiteral("project-b")).isEmpty());
#else
    QFAIL("Forward contract directory was not supplied by the product build");
#endif
}

void RuntimeTests::handshakeRejectsMalformedWelcome()
{
    Scada::ForwardWelcome welcome;
    const auto original = encodedWelcome();
    QVERIFY(Scada::ForwardHandshakeCodec::decodeWelcome(original, &welcome));
    auto object = QJsonDocument::fromJson(original).object();
    object.insert(QStringLiteral("unknown"), true);
    QVERIFY(!Scada::ForwardHandshakeCodec::decodeWelcome(
        QJsonDocument(object).toJson(QJsonDocument::Compact), &welcome));
    object = QJsonDocument::fromJson(original).object();
    object.insert(QStringLiteral("protocolVersion"), QStringLiteral("2"));
    QVERIFY(!Scada::ForwardHandshakeCodec::decodeWelcome(
        QJsonDocument(object).toJson(QJsonDocument::Compact), &welcome));
    object = QJsonDocument::fromJson(original).object();
    object.insert(QStringLiteral("sessionEpoch"), QStringLiteral("18446744073709551616"));
    QVERIFY(!Scada::ForwardHandshakeCodec::decodeWelcome(
        QJsonDocument(object).toJson(QJsonDocument::Compact), &welcome));
    object = QJsonDocument::fromJson(original).object();
    object.insert(QStringLiteral("projects"), QJsonArray{
        QJsonObject{{QStringLiteral("projectId"), QStringLiteral("project-b")},
                    {QStringLiteral("expectedConfigRevision"), QJsonValue(QJsonValue::Null)}},
        QJsonObject{{QStringLiteral("projectId"), QStringLiteral("project-a")},
                    {QStringLiteral("expectedConfigRevision"), QStringLiteral("revision-4")}}});
    QVERIFY(!Scada::ForwardHandshakeCodec::decodeWelcome(
        QJsonDocument(object).toJson(QJsonDocument::Compact), &welcome));
    QVERIFY(!Scada::ForwardHandshakeCodec::decodeWelcome(
        QByteArray(Scada::ForwardHandshakeCodec::MaximumWelcomeBytes + 1, ' '), &welcome));
    auto hello = handshakeHello();
    hello.instanceId = QStringLiteral("instance-2");
    QVERIFY(!Scada::ForwardHandshakeCodec::matchesHello(hello, welcome));
    hello = handshakeHello();
    hello.maxBatchBytes = 1024;
    QVERIFY(!Scada::ForwardHandshakeCodec::matchesHello(hello, welcome));
    hello = handshakeHello();
    hello.mode = Scada::ForwardMode::Independent;
    QVERIFY(!Scada::ForwardHandshakeCodec::matchesHello(hello, welcome));
    hello = handshakeHello();
    hello.nodeId = QStringLiteral("invalid node");
    QByteArray payload;
    QVERIFY(!Scada::ForwardHandshakeCodec::encodeHello(hello, &payload));
}

void RuntimeTests::prepareDoesNotChangeRuntimeAndActivateReportsActual()
{
    Scada::ManagedConfigService service;
    const QByteArray prepare = preparePayload();
    QByteArray result;
    QString error;
    QVERIFY2(service.prepare(prepare, configWelcome(), &result,
                             std::make_shared<SimulatedFactory>(), {}, &error),
             qPrintable(error));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("prepared")));
    QVERIFY(QJsonDocument::fromJson(result).object().value(
        QStringLiteral("actualRevision")).isNull());
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Ready);
    QVERIFY(service.actualRevision().isEmpty());

    QSignalSpy replies(&service, &Scada::ManagedConfigService::resultReady);
    QVERIFY(service.activate(activatePayload(prepare), configWelcome()));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 2000);
    const auto applied = QJsonDocument::fromJson(replies[0][0].toByteArray()).object();
    QCOMPARE(applied.value(QStringLiteral("phase")), QJsonValue(QStringLiteral("applied")));
    QCOMPARE(applied.value(QStringLiteral("actualRevision")),
             QJsonValue(QStringLiteral("revision-4")));
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-4"));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Running);
    QVERIFY(service.activate(activatePayload(prepare), configWelcome()));
    QCOMPARE(replies.size(), 2);
    QCOMPARE(QJsonDocument::fromJson(replies[1][0].toByteArray()).object()
                 .value(QStringLiteral("phase")), QJsonValue(QStringLiteral("applied")));
    QJsonObject next = QJsonDocument::fromJson(prepare).object();
    next.insert(QStringLiteral("publicationId"), QStringLiteral("publication-2"));
    next.insert(QStringLiteral("configRevision"), QStringLiteral("revision-5"));
    next.insert(QStringLiteral("expectedActualRevision"), QStringLiteral("revision-4"));
    auto nextWelcome = configWelcome();
    nextWelcome.expectedConfigRevisions.insert(QStringLiteral("project-a"),
                                               QStringLiteral("revision-4"));
    QByteArray nextResult;
    QVERIFY(service.prepare(QJsonDocument(next).toJson(QJsonDocument::Compact),
                            nextWelcome, &nextResult, std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(nextResult).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("prepared")));
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-4"));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Running);
    const auto nextBytes = QJsonDocument(next).toJson(QJsonDocument::Compact);
    QVERIFY(service.activate(activatePayload(nextBytes), nextWelcome));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 3, 2000);
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-5"));
    QCOMPARE(QJsonDocument::fromJson(replies[2][0].toByteArray()).object().value("phase"), QJsonValue("applied"));
    QVERIFY(service.runtime().stop());
    QTRY_COMPARE_WITH_TIMEOUT(service.runtime().state(), ProjectRuntimeState::Stopped, 2000);
    QVERIFY(service.actualRevision().isEmpty());
}

void RuntimeTests::configStateProofRequiresScopedQueryAndCommittedRuntime()
{
    QTemporaryDir directory;
    const QString path = directory.filePath("applied.json");
    const auto queryObject = QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},
        {"messageType","QueryConfigState"},{"requestId","query-1"},{"projectId","project-a"},
        {"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","7"}};
    const QByteArray query=QJsonDocument(queryObject).toJson(QJsonDocument::Compact);
    const auto welcome=configWelcome();
    const auto digest=QString::fromLatin1(QCryptographicHash::hash(encodedProject(),QCryptographicHash::Sha256).toHex());
    {
        Scada::ManagedConfigService service(1000,path);
        QByteArray response;
        QVERIFY(service.configStateResponse(query,welcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
        auto emptyWelcome=welcome;emptyWelcome.negotiatedCapabilities.insert("configEmptyStateV1");
        emptyWelcome.expectedConfigRevisions["project-a"]={};
        QVERIFY(service.configStateResponse(query,emptyWelcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("empty"));
        {QFile corrupt(path);QVERIFY(corrupt.open(QIODevice::WriteOnly));corrupt.write("corrupt");}
        QVERIFY(service.configStateResponse(query,emptyWelcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
        Scada::ManagedConfigService failedRestore(1000,path);QVERIFY(!failedRestore.restore(u"node-1"));
        QVERIFY(QFile::remove(path));
        QVERIFY(failedRestore.configStateResponse(query,emptyWelcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));

        for (const auto &field : {QStringLiteral("nodeId"),QStringLiteral("instanceId"),
                                 QStringLiteral("sessionEpoch"),QStringLiteral("projectId")}) {
            auto invalid=queryObject;invalid[field]="wrong";
            QVERIFY(!service.configStateResponse(QJsonDocument(invalid).toJson(QJsonDocument::Compact),welcome,&response));
        }
        for (const auto &invalid : {QByteArray("{"),QByteArray(4097,'x'),QByteArray("[]")})
            QVERIFY(!service.configStateResponse(invalid,welcome,&response));
        auto extra=queryObject;extra["extra"]=true;
        QVERIFY(!service.configStateResponse(QJsonDocument(extra).toJson(QJsonDocument::Compact),welcome,&response));
        auto future=queryObject;future["schemaVersion"]=2;
        QVERIFY(!service.configStateResponse(QJsonDocument(future).toJson(QJsonDocument::Compact),welcome,&response));
        auto badId=queryObject;badId["requestId"]="../invalid";
        QVERIFY(!service.configStateResponse(QJsonDocument(badId).toJson(QJsonDocument::Compact),welcome,&response));
        auto newSession=welcome;newSession.sessionEpoch=8;
        QVERIFY(!service.configStateResponse(query,newSession,&response));
        const auto prepared=preparePayload();QByteArray result;
        QVERIFY(service.prepare(prepared,welcome,&result,std::make_shared<SimulatedFactory>()));
        QVERIFY(service.configStateResponse(query,welcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
        QVERIFY(service.activate(activatePayload(prepared),welcome));
        QVERIFY(service.configStateResponse(query,welcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
        QTRY_COMPARE_WITH_TIMEOUT(service.actualRevision(),QStringLiteral("revision-4"),2000);
        QVERIFY(service.configStateResponse(query,welcome,&response));
        const auto committed=QJsonDocument::fromJson(response).object();
        QCOMPARE(committed.value("messageType"),QJsonValue("ConfigState"));
        QCOMPARE(committed.value("state"),QJsonValue("committed"));
        QCOMPARE(committed.value("publicationId"),QJsonValue("publication-1"));
        QCOMPARE(committed.value("actualRevision"),QJsonValue("revision-4"));
        QCOMPARE(committed.value("modelSha256"),QJsonValue(digest));
        QCOMPARE(committed.value("requestId"),queryObject.value("requestId"));
        QVERIFY(service.runtime().stop());
        QTRY_COMPARE_WITH_TIMEOUT(service.runtime().state(),ProjectRuntimeState::Stopped,2000);
        QVERIFY(service.configStateResponse(query,welcome,&response));
        QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
    }
    Scada::ManagedConfigService restored(1000,path);
    QVERIFY(restored.restore(u"node-1",std::make_shared<SimulatedFactory>()));
    QByteArray response;
    QVERIFY(restored.configStateResponse(query,welcome,&response));
    QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
    QTRY_COMPARE_WITH_TIMEOUT(restored.actualRevision(),QStringLiteral("revision-4"),2000);
    QVERIFY(restored.configStateResponse(query,welcome,&response));
    const auto recovered=QJsonDocument::fromJson(response).object();
    QCOMPARE(recovered.value("state"),QJsonValue("committed"));
    QCOMPARE(recovered.value("publicationId"),QJsonValue("publication-1"));
    QCOMPARE(recovered.value("modelSha256"),QJsonValue(digest));
    auto otherWelcome=welcome;otherWelcome.nodeId="another-node";
    auto otherQuery=queryObject;otherQuery["nodeId"]=otherWelcome.nodeId;
    QVERIFY(restored.configStateResponse(QJsonDocument(otherQuery).toJson(QJsonDocument::Compact),otherWelcome,&response));
    QCOMPARE(QJsonDocument::fromJson(response).object().value("state"),QJsonValue("unknown"));
    QVERIFY(restored.runtime().stop());
}


void RuntimeTests::observationUpgradeSendsDistinctCapturesAndBindsAnchorOverTls_data(){
    QTest::addColumn<bool>("capacityFailure");QTest::addColumn<bool>("analog");QTest::addColumn<bool>("replaceConfig");QTest::addColumn<QString>("pauseCursor");QTest::addColumn<bool>("delayRawReceipt");
    QTest::newRow("schema1-to-schema2-bool-derived-while-pending")<<false<<false<<false<<QString{}<<false;
    QTest::newRow("schema1-to-schema2-analog-derived-while-pending")<<false<<true<<false<<QString{}<<false;
    QTest::newRow("asynchronous-schema2-capture-limit-closes-session")<<true<<false<<false<<QString{}<<false;
    QTest::newRow("schema2-replacement-retains-config-session-and-original-fifo")<<false<<false<<true<<QString{}<<false;
    QTest::newRow("activation-discards-queued-event-cursor-and-source-callbacks")<<false<<false<<false<<QString("event")<<false;
    QTest::newRow("activation-discards-queued-observation-cursor-and-source-callbacks")<<false<<false<<false<<QString("observation")<<false;
    QTest::newRow("raw-catchup-does-not-start-new-snapshot-boundary-deadline")<<false<<false<<false<<QString{}<<true;
}
void RuntimeTests::observationUpgradeSendsDistinctCapturesAndBindsAnchorOverTls(){
    namespace R=PowerComm::ForwardWire::Recovery;
    QFETCH(bool,capacityFailure);QFETCH(bool,analog);QFETCH(bool,replaceConfig);QFETCH(QString,pauseCursor);QFETCH(bool,delayRawReceipt);
    if(!QSslSocket::supportsSsl()||QStandardPaths::findExecutable("openssl").isEmpty())QSKIP("TLS/OpenSSL unavailable");
    QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(makeTestCertificate(directory.path(),"localhost"));QVERIFY(makeTestCertificate(directory.path(),"client"));
    PowerCommForwarder::DurableEventQueue events;QSignalSpy eventReady(&events,&PowerCommForwarder::DurableEventQueue::ready);QVERIFY(events.open(directory.filePath("events.db")));QTRY_COMPARE(eventReady.size(),1);QVERIFY(eventReady[0][0].toBool());
    PowerCommForwarder::DurableObservationQueue observations;QSignalSpy ready(&observations,&PowerCommForwarder::DurableObservationQueue::ready),pages(&observations,&PowerCommForwarder::DurableObservationQueue::pageReady),deleted(&observations,&PowerCommForwarder::DurableObservationQueue::acknowledged),failed(&observations,&PowerCommForwarder::DurableObservationQueue::failed);observations.open(directory.filePath("observations.db"));QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());
    auto model=projectWithDerivedOutput();if(analog){for(auto &p:model.points){p.kind=PointKind::Measurement;p.valueType=ValueType::Real;}for(auto &b:model.bindings)if(auto *address=std::get_if<Iec104Address>(&b.address))address->typeId=13;model.mappings[0].operation=MappingOperation::Direct;}const auto binding=model.bindings.first();const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));const auto path=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    auto factory=std::make_shared<SimulatedFactory>();Scada::ManagedConfigService service(5000,path);service.setEventQueue(&events);service.setObservationQueue(&observations);QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1",factory));QTRY_COMPARE(restored.size(),1);QVERIFY(restored[0][0].toBool());QTRY_VERIFY(observations.status()["captureActive"].toBool());
    QSignalSpy projected(service.pointSource(),&Scada::ManagedPointSource::projectedObserved);
    const auto capture1=service.captureId(),stream1=observations.status()["streamId"].toString();QCOMPARE(observations.status()["recordSchemaVersion"],QJsonValue(1));const auto generation=service.runtime().channelManager()->statistics(binding.channelId).value().generation;auto original=streamEvent(binding,1,generation,false);if(analog)original.current.value=17.5;QVERIFY(service.runtime().pointStore()->update(original.current,original.propagation));QTRY_COMPARE(service.pointSource()->latest().size(),1);QTRY_VERIFY(observations.status()["nextSequence"].toString().toULongLong()>=3);
    if(!analog&&!capacityFailure&&!replaceConfig&&pauseCursor.isEmpty()){
        // Non-input derived events advance the shared Store FIFO but do not
        // add original observations. A later snapshot must not wait forever
        // for an ACK covering records that never belonged to this capture.
        const auto inputStore=service.lastObservedInputStoreSequence();QVERIFY(inputStore>0);
        auto derived=original.current;const auto &output=model.bindings.last();derived.pointId=output.pointId;
        PropagationContext provenance;provenance.originBindingId=output.id;provenance.originChannelId=output.channelId;
        provenance.originGeneration=generation;provenance.hopCount=1;
        for(int i=0;i<1025;++i){derived.value=bool(i%2);QVERIFY(service.runtime().pointStore()->update(derived,provenance));
            if(i%64==63)QCoreApplication::processEvents();}
        QTRY_VERIFY(service.pointSource()->lastStoreSequence()>=inputStore+1025);
        QCOMPARE(service.lastObservedInputStoreSequence(),inputStore);
    }
    observations.requestPage("before-upgrade",stream1);QTRY_COMPARE(pages.size(),1);const auto preserved=pages[0][1].toJsonObject()["records"].toArray();QCOMPARE(preserved.size(),2);const QJsonValue epoch1=preserved[0].toObject().value("context").toObject().value("monotonicEpoch");
    if(capacityFailure){QSignalSpy started(&observations,&PowerCommForwarder::DurableObservationQueue::captureStarted);for(int i=0;i<63;++i){auto context=preserved[0].toObject()["context"].toObject();context["captureId"]=QStringLiteral("capacity-%1").arg(i);context["monotonicEpoch"]=QStringLiteral("capacity-epoch-%1").arg(i);QVERIFY(observations.beginCapture(context,1));}QTRY_COMPARE(started.size(),63);QCOMPARE(failed.size(),0);}
    QSslServer server;server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));QVERIFY(server.listen(QHostAddress::LocalHost,0));QPointer<QSslSocket> socket;QObject::connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket *>(server.nextPendingConnection());});
    auto hello=handshakeHello();hello.appliedConfigRevision="revision-4";hello.maxBatchBytes=64*1024;hello.supportedValueKinds.unite({"singlePoint","float64"});hello.capabilities.unite({"configReplace","alarmRecoveryAnchorV1","capabilityNegotiationV1","recoveryObservationBoundariesV1","recoveryObservationTransportV2","recoveryObservationsV1","recoveryObservationsV2"});
    auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();welcome["maxBatchBytes"]=64*1024;auto projects=welcome["projects"].toArray();auto registered=projects[0].toObject();registered["expectedConfigRevision"]="revision-4";projects[0]=registered;welcome["projects"]=projects;welcome["negotiatedCapabilities"]=QJsonArray{"alarmRecoveryAnchorV1","capabilityNegotiationV1","recoveryObservationBoundariesV1","recoveryObservationTransportV2","recoveryObservationsV1","recoveryObservationsV2"};
    Scada::ManagedScadaTlsClient client(nullptr,delayRawReceipt?1000:5000);
    bool cursorPauseInjected=false;QString cursorPauseError;
    auto pauseBeforeCursorDelivery=[&](const QString &kind,const QString &id) {
        if(pauseCursor!=kind||cursorPauseInjected)return;
        cursorPauseInjected=true;
        auto replacement=QJsonDocument::fromJson(preparePayload(encoded.value())).object();
        replacement["publicationId"]="publication-during-cursor";replacement["configRevision"]="revision-5";
        replacement["expectedActualRevision"]="revision-4";replacement["requiredCapabilities"]=QJsonArray{"configReplace"};
        const auto replacementBytes=QJsonDocument(replacement).toJson(QJsonDocument::Compact);
        QByteArray preparedReply;
        if(!client.welcome()||!service.prepare(replacementBytes,*client.welcome(),&preparedReply,factory,hello.capabilities)
            ||QJsonDocument::fromJson(preparedReply).object()["phase"]!=QJsonValue("prepared")) {
            cursorPauseError="prepare failed before cursor pause";return;
        }
        if(projected.isEmpty()){cursorPauseError="missing source callback fixture";return;}
        const auto observation=qvariant_cast<Scada::ProjectedPointObservation>(projected[0][0]);
        auto *source=service.pointSource();
        // Auto connections queue these deliveries to the client owner. Joining
        // here keeps all of them behind the accepted activation pause below.
        std::thread producer([&,source,observation,id,kind] {
            source->projectedObserved(observation);source->invalidated();
            const QJsonObject stale{{"errorCode","OLD_CURSOR_CALLBACK"}};
            if(kind=="event")events.recoveryCursorReady(id,stale);
            else observations.cursorReady(id,stale);
        });
        producer.join();
        if(!service.activate(activatePayload(replacementBytes),*client.welcome()))
            cursorPauseError="activation failed before queued cursor delivery";
    };
    QObject::connect(&events,&PowerCommForwarder::DurableEventQueue::recoveryCursorReady,&service,
        [&](const QString &id,const QJsonObject &){pauseBeforeCursorDelivery("event",id);});
    QObject::connect(&observations,&PowerCommForwarder::DurableObservationQueue::cursorReady,&service,
        [&](const QString &id,const QJsonObject &){pauseBeforeCursorDelivery("observation",id);});
    QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",testTlsConfiguration(directory.path(),"client","localhost"),hello,&service,factory));QTRY_VERIFY(socket);QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    if(!pauseCursor.isEmpty()) {
        QJsonObject reply;
        for(int i=0;i<24&&reply.isEmpty();++i) {
            const auto frame=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
            if(frame["messageType"]==QJsonValue("ConfigResult"))reply=frame;
            else {
                QCOMPARE(frame["messageType"],QJsonValue("RecoveryObservationBatch"));
                const auto records=frame["records"].toArray();QVERIFY(!records.isEmpty());
                const auto next=records.last().toObject()["sequence"].toString().toULongLong()+1;
                socket->write(tlsFrame(R::encode(R::receipt(frame,QStringLiteral("cursor-prefix-%1").arg(i),next))));
            }
        }
        QVERIFY2(cursorPauseError.isEmpty(),qPrintable(cursorPauseError));QVERIFY(cursorPauseInjected);
        QCOMPARE(reply["messageType"],QJsonValue("ConfigResult"));QCOMPARE(reply["phase"],QJsonValue("applied"));
        QCOMPARE(reply["actualRevision"],QJsonValue("revision-5"));QVERIFY(client.isReady());
        QTest::qWait(300);QVERIFY(client.isReady());QVERIFY(buffer.isEmpty());QCOMPARE(socket->bytesAvailable(),qint64(0));
        client.disconnectFromScada();QVERIFY(service.runtime().stop());return;
    }
    if(capacityFailure){QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(),2000);QCOMPARE(failed[0][0].toString(),QStringLiteral("OBSERVATION_CAPTURE_LIMIT"));QVERIFY(!service.recoveryCaptureValid());QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(),1000);QVERIFY(!service.observationMonoAvailable());QCOMPARE(observations.status()["recordSchemaVersion"],QJsonValue(1));QVERIFY(service.runtime().stop());return;}
    QMap<QString,QString> captureStreams;QJsonArray oldSent;QJsonObject anchor,boundary;bool oldClosed=false,newFence=false,derivedWhilePending=false,currentCaptureAcknowledged=false;int receipts=0;
    for(int i=0;i<24&&(!oldClosed||!newFence||anchor.isEmpty()||boundary.isEmpty());++i){const auto wire=takeTlsFrame(socket,&buffer);QVERIFY(!wire.isEmpty());const auto message=QJsonDocument::fromJson(wire).object();const auto type=message["messageType"].toString();
        if(type==u"RecoveryObservationBatch"){QVERIFY(R::batch(message));const auto stream=message["streamId"].toString();const auto rows=message["records"].toArray();for(const auto &v:rows){const auto r=v.toObject();const auto context=r["context"].toObject();const auto capture=context["captureId"].toString();if(captureStreams.contains(capture))QCOMPARE(captureStreams[capture],stream);else captureStreams[capture]=stream;
            if(r["schemaVersion"]==QJsonValue(1)){QCOMPARE(capture,capture1);QCOMPARE(stream,stream1);QVERIFY(!r.contains("fence"));oldSent.append(r);if(r["kind"]==QJsonValue("gap")&&r["reason"]==QJsonValue("captureStopped"))oldClosed=true;}
            else{QCOMPARE(r["schemaVersion"],QJsonValue(2));QVERIFY(capture!=capture1);QVERIFY(stream!=stream1);QCOMPARE(capture,service.captureId());QVERIFY(context["monotonicEpoch"]!=epoch1);if(r["kind"]==QJsonValue("clockFence"))newFence=true;}}
            if(delayRawReceipt&&!receipts){QTest::qWait(1200);QVERIFY2(client.isReady(),"Collecting raw catchup uses raw deadlines, not the future snapshot boundary deadline");}
            const auto next=rows.last().toObject()["sequence"].toString().toULongLong()+1;const auto ack=R::receipt(message,QStringLiteral("accepted-%1").arg(++receipts),next);QVERIFY(R::ack(ack));socket->write(tlsFrame(R::encode(ack)));
            if(rows.last().toObject()["context"].toObject()["captureId"]==QJsonValue(service.captureId()))currentCaptureAcknowledged=true;
        }else if(type==u"BeginPointSnapshot"){
            QVERIFY2(currentCaptureAcknowledged,"Snapshot cannot freeze before an ACK for the current raw capture");
        }else if(type==u"EndPointSnapshot"){QJsonObject ack{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DataAck"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId",hello.instanceId},{"configRevision","revision-4"},{"streamId",message["streamId"]},{"streamKind","point"},{"sessionEpoch","7"},{"nextSequence","1"},{"level","received"},{"checkpointId",QJsonValue::Null},{"committedConsumers",QJsonArray{}}};socket->write(tlsFrame(R::encode(ack)));}
        else if(type==u"AlarmRecoveryAnchor"){anchor=message;
            // A derived/output Store event advances the shared FIFO while this
            // anchor still awaits its receipt. It is outside the frozen input
            // binding set and must not look like an original source generation.
            auto derived=original.current;const auto &output=model.bindings.last();derived.pointId=output.pointId;if(analog)derived.value=18.25;else derived.value=true;PropagationContext provenance;provenance.originBindingId=output.id;provenance.originChannelId=output.channelId;provenance.originGeneration=generation;provenance.hopCount=1;const auto before=service.pointSource()->lastStoreSequence();QVERIFY(service.runtime().pointStore()->update(derived,provenance));QTRY_VERIFY(service.pointSource()->lastStoreSequence()>before);QVERIFY(client.isReady());derivedWhilePending=true;
            QJsonObject ack;for(const auto key:{"protocolVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","anchorId"})ack[key]=message[key];ack["schemaVersion"]=1;ack["messageType"]="AlarmRecoveryAnchorAck";ack["status"]="locallyPersisted";socket->write(tlsFrame(R::encode(ack)));}
        else if(type==u"RecoveryObservationBoundary"){boundary=message;auto ack=message;for(const auto key:{"pointStreamId","snapshotId","snapshotChunksSha256","cursor"})ack.remove(key);ack["messageType"]="RecoveryObservationBoundaryAck";ack["status"]="locallyPersisted";QCOMPARE(ack.size(),11);socket->write(tlsFrame(R::encode(ack)));}
    }
    QVERIFY(oldClosed);QVERIFY(newFence);QVERIFY(derivedWhilePending);QCOMPARE(captureStreams.size(),2);QCOMPARE(oldSent.size(),preserved.size()+1);for(qsizetype i=0;i<preserved.size();++i)QCOMPARE(R::encode(oldSent[i].toObject()),R::encode(preserved[i].toObject()));
    QCOMPARE(anchor["schemaVersion"],QJsonValue(2));QCOMPARE(anchor["captureId"],QJsonValue(service.captureId()));QCOMPARE(anchor["observationCursor"],boundary["cursor"]);QCOMPARE(anchor["observationBoundaryId"],boundary["boundaryId"]);QCOMPARE(anchor["captureId"],boundary["cursor"].toObject()["context"].toObject()["captureId"]);QTRY_VERIFY(deleted.size()>=receipts);QVERIFY(client.isReady());QCOMPARE(failed.size(),0);
    const auto capture2=service.captureId(),stream2=observations.status()["streamId"].toString();
    if(replaceConfig){
        // Leave a real transmitted V2 prefix unacknowledged while replacing
        // the revision. No transport pause may erase or relabel these bytes.
        const auto held=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
        QCOMPARE(held["messageType"],QJsonValue("RecoveryObservationBatch"));QVERIFY(R::batch(held));QCOMPARE(held["schemaVersion"],QJsonValue(2));QCOMPARE(held["streamId"],QJsonValue(stream2));
        QJsonArray unacknowledgedSent=held["records"].toArray();qsizetype unacknowledgedFrames=1;
        const auto takeConfigResult=[&](QJsonObject *result){
            for(qsizetype i=0;i<=R::MaximumInFlightFrames;++i){
                const auto message=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
                if(message["messageType"]==QJsonValue("ConfigResult")){*result=message;return true;}
                if(!R::batch(message)||message["streamId"]!=QJsonValue(stream2)
                    ||message["schemaVersion"]!=QJsonValue(2)||message["configRevision"]!=QJsonValue("revision-4")
                    ||++unacknowledgedFrames>R::MaximumInFlightFrames)return false;
                for(const auto &value:message["records"].toArray()){
                    const auto record=value.toObject();
                    if(record["context"].toObject()["captureId"]!=QJsonValue(capture2)
                        ||record["sequence"].toString().toULongLong()!=unacknowledgedSent.last().toObject()["sequence"].toString().toULongLong()+1)return false;
                    unacknowledgedSent.append(value);
                }
            }
            return false;
        };
        QJsonArray beforeReplacement;auto readBefore=QObject::connect(&observations,&PowerCommForwarder::DurableObservationQueue::pageReady,&service,[&](const QString &id,const QJsonObject &page){if(id=="before-replacement")beforeReplacement=page["records"].toArray();});
        observations.requestPage("before-replacement",stream2);QTRY_VERIFY(!beforeReplacement.isEmpty());QObject::disconnect(readBefore);
        const auto deletesBefore=deleted.size();QSignalSpy disconnected(&client,&Scada::ManagedScadaTlsClient::disconnected);
        auto replacement=QJsonDocument::fromJson(preparePayload(encoded.value())).object();replacement["publicationId"]="publication-replace-v2";replacement["configRevision"]="revision-5";replacement["expectedActualRevision"]="revision-4";replacement["requiredCapabilities"]=QJsonArray{"configReplace"};
        const auto replacementBytes=QJsonDocument(replacement).toJson(QJsonDocument::Compact);
        socket->write(tlsFrame(replacementBytes));QJsonObject preparedReply;QVERIFY(takeConfigResult(&preparedReply));QCOMPARE(preparedReply["phase"],QJsonValue("prepared"));QCOMPARE(preparedReply["publicationId"],replacement["publicationId"]);
        auto wrong=QJsonDocument::fromJson(activatePayload(replacementBytes)).object();wrong["sessionEpoch"]="8";socket->write(tlsFrame(R::encode(wrong)));QJsonObject denied;QVERIFY(takeConfigResult(&denied));QCOMPARE(denied["phase"],QJsonValue("rejected"));QCOMPARE(denied["errorCode"],QJsonValue("STALE_SESSION"));QVERIFY(!service.isApplying());QCOMPARE(service.actualRevision(),QString("revision-4"));
        const auto heldRows=held["records"].toArray();const auto heldReceipt=R::receipt(held,"late-old-receipt",heldRows.last().toObject()["sequence"].toString().toULongLong()+1);QVERIFY(R::ack(heldReceipt));
        auto lateBoundary=boundary;for(const auto key:{"pointStreamId","snapshotId","snapshotChunksSha256","cursor"})lateBoundary.remove(key);lateBoundary["messageType"]="RecoveryObservationBoundaryAck";lateBoundary["status"]="locallyPersisted";
        QJsonObject latePoint{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DataAck"},
            {"projectId","project-a"},{"nodeId","node-1"},{"instanceId",hello.instanceId},{"configRevision","revision-4"},
            {"streamId",anchor["pointStreamId"]},{"streamKind","point"},{"sessionEpoch","7"},{"nextSequence","1"},
            {"level","received"},{"checkpointId",QJsonValue::Null},{"committedConsumers",QJsonArray{}}};
        QJsonObject lateAnchor;for(const auto key:{"protocolVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","anchorId"})lateAnchor[key]=anchor[key];
        lateAnchor["schemaVersion"]=1;lateAnchor["messageType"]="AlarmRecoveryAnchorAck";lateAnchor["status"]="locallyPersisted";
        socket->write(tlsFrame(activatePayload(replacementBytes))+tlsFrame(R::encode(heldReceipt))
            +tlsFrame(R::encode(lateBoundary))+tlsFrame(R::encode(latePoint))+tlsFrame(R::encode(lateAnchor)));
        QJsonObject applied;QVERIFY2(takeConfigResult(&applied),"Controlled V2 capture replacement must preserve the authenticated configuration reply channel");
        const QJsonObject expectedApplied{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ConfigResult"},
            {"projectId",replacement["projectId"]},{"nodeId",replacement["nodeId"]},{"instanceId",replacement["instanceId"]},
            {"sessionEpoch",replacement["sessionEpoch"]},{"publicationId",replacement["publicationId"]},
            {"targetRevision",replacement["configRevision"]},{"phase","applied"},
            {"actualRevision",replacement["configRevision"]},{"errorCode",QJsonValue::Null}};
        QCOMPARE(applied,expectedApplied);
        QCOMPARE(disconnected.size(),0);QVERIFY(client.isReady());QCOMPARE(service.actualRevision(),QString("revision-5"));QVERIFY(!service.isApplying());
        Scada::ManagedConfigSnapshot saved;QVERIFY(Scada::ManagedConfigSnapshotStore(path).load(&saved));QCOMPARE(saved.configRevision,QString("revision-5"));QCOMPARE(saved.publicationId,QString("publication-replace-v2"));
        QTRY_VERIFY(observations.status()["captureActive"].toBool()&&observations.status()["recordSchemaVersion"]==QJsonValue(1)&&observations.status()["streamId"]!=QJsonValue(stream2));QVERIFY(service.captureId()!=capture2);QVERIFY(!service.observationMonoAvailable());
        QJsonArray afterReplacement;auto readAfter=QObject::connect(&observations,&PowerCommForwarder::DurableObservationQueue::pageReady,&service,[&](const QString &id,const QJsonObject &page){if(id=="after-replacement")afterReplacement=page["records"].toArray();});
        observations.requestPage("after-replacement",stream2);QTRY_VERIFY(!afterReplacement.isEmpty());QObject::disconnect(readAfter);
        QVERIFY(afterReplacement.size()>beforeReplacement.size());for(qsizetype i=0;i<beforeReplacement.size();++i)QCOMPARE(R::encode(afterReplacement[i].toObject()),R::encode(beforeReplacement[i].toObject()));
        for(const auto &record:unacknowledgedSent)QVERIFY(afterReplacement.contains(record));
        QCOMPARE(afterReplacement.last().toObject()["kind"],QJsonValue("gap"));QCOMPARE(afterReplacement.last().toObject()["schemaVersion"],QJsonValue(2));QCOMPARE(deleted.size(),deletesBefore);
        // The suspended old session never resumes point/recovery traffic for
        // the new revision. A fresh handshake must establish that authority.
        QTest::qWait(300);QVERIFY(buffer.isEmpty());QCOMPARE(socket->bytesAvailable(),qint64(0));QCOMPARE(disconnected.size(),0);QCOMPARE(failed.size(),0);
        client.disconnectFromScada();QVERIFY(service.runtime().stop());return;
    }
    client.disconnectFromScada();QVERIFY(service.enableObservationMono());QCOMPARE(service.captureId(),capture2);QCOMPARE(observations.status()["streamId"],QJsonValue(stream2));QVERIFY(service.runtime().stop());
}

void RuntimeTests::optionalObservationCaptureStopsWhileSoeContinues(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    PowerCommForwarder::DurableEventQueue events;QSignalSpy eventReady(&events,&PowerCommForwarder::DurableEventQueue::ready);
    QVERIFY(events.open(dir.filePath("events.sqlite")));QTRY_COMPARE(eventReady.size(),1);QVERIFY(eventReady[0][0].toBool());
    PowerCommForwarder::DurableObservationQueue observations;QSignalSpy ready(&observations,&PowerCommForwarder::DurableObservationQueue::ready);
    observations.open(dir.filePath("observations.sqlite"));QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());
    auto model=project();auto binding=streamBinding(1);binding.channelId={"input"};
    PointDefinition point;point.id=binding.pointId;point.name="shared-source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));
    const auto path=dir.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    Scada::ManagedConfigService service(5000,path);service.setEventQueue(&events);service.setObservationQueue(&observations);
    QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1",std::make_shared<SimulatedFactory>()));QTRY_COMPARE(restored.size(),1);QVERIFY(restored[0][0].toBool());
    const auto generation=service.runtime().channelManager()->statistics(binding.channelId).value().generation;
    auto event=streamEvent(binding,1,generation,true);event.current.eventKind=PointEventKind::SequenceOfEvents;
    QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));QTRY_COMPARE(events.status()["count"].toInt(),1);QTRY_COMPARE(observations.status()["retainedCount"].toInt(),1);
    const auto capture=service.captureId(),oldStream=observations.status()["streamId"].toString();
    QVERIFY(service.setObservationCaptureEnabled(false));QTRY_VERIFY(!observations.status()["captureActive"].toBool());
    QVERIFY(service.canRecoveryAnchor());QCOMPARE(service.captureId(),capture);QVERIFY(!service.enableObservationMono());
    event.current.value=false;QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));QTRY_COMPARE(events.status()["count"].toInt(),2);
    QCOMPARE(observations.status()["retainedCount"].toInt(),1);QCOMPARE(service.observationBufferStatus()["pending"].toInt(),0);
    QVERIFY(service.setObservationCaptureEnabled(true));QTRY_VERIFY(observations.status()["captureActive"].toBool());
    QVERIFY(service.captureId()!=capture);QVERIFY(observations.status()["streamId"].toString()!=oldStream);
    event.current.value=true;QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));QTRY_COMPARE(events.status()["count"].toInt(),3);QTRY_COMPARE(observations.status()["retainedCount"].toInt(),2);
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::invalidatedV2BacklogDoesNotBreakFreshTlsPointStream(){
    if(!QSslSocket::supportsSsl()||QStandardPaths::findExecutable("openssl").isEmpty())QSKIP("TLS/OpenSSL unavailable");
    QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(makeTestCertificate(directory.path(),"localhost"));QVERIFY(makeTestCertificate(directory.path(),"client"));
    PowerCommForwarder::DurableEventQueue events;QSignalSpy eventReady(&events,&PowerCommForwarder::DurableEventQueue::ready);QVERIFY(events.open(directory.filePath("events.db")));QTRY_COMPARE(eventReady.size(),1);QVERIFY(eventReady[0][0].toBool());
    PowerCommForwarder::DurableObservationQueue observations;
    QSignalSpy ready(&observations,&PowerCommForwarder::DurableObservationQueue::ready),pages(&observations,&PowerCommForwarder::DurableObservationQueue::pageReady),deleted(&observations,&PowerCommForwarder::DurableObservationQueue::acknowledged);
    observations.open(directory.filePath("observations.db"));QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());
    auto model=project();auto binding=streamBinding(1);binding.channelId={"input"};PointDefinition point;point.id=binding.pointId;point.name="realtime-source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));const auto path=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    auto factory=std::make_shared<SimulatedFactory>();Scada::ManagedConfigService service(5000,path);service.setEventQueue(&events);service.setObservationQueue(&observations);QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1",factory));QTRY_COMPARE(restored.size(),1);QVERIFY(restored[0][0].toBool());QTRY_VERIFY(observations.status()["captureActive"].toBool());
    const auto oldStream=observations.status()["streamId"].toString();const auto generation=service.runtime().channelManager()->statistics(binding.channelId).value().generation;
    auto original=streamEvent(binding,1,generation,true);QVERIFY(service.runtime().pointStore()->update(original.current,original.propagation));QTRY_COMPARE(service.pointSource()->latest().size(),1);
    QVERIFY(service.enableObservationMono());QTRY_VERIFY(service.observationMonoAvailable());const auto stream=observations.status()["streamId"].toString();QVERIFY(stream!=oldStream);
    // Retire the prior schema-1 prefix so this session encounters V2 first.
    observations.requestPage("old-prefix",oldStream);QTRY_COMPARE(pages.size(),1);const auto oldRows=pages[0][1].toJsonObject()["records"].toArray();QVERIFY(!oldRows.isEmpty());
    observations.acknowledge(oldStream,oldRows.last().toObject()["sequence"].toString().toULongLong()+1,"old-prefix-checkpoint");QTRY_COMPARE(deleted.size(),1);
    QTest::qWait(300);
    auto *input=factory->endpoints.value(binding.channelId.value);QVERIFY(input);
    EndpointDataEvent unmatched;unmatched.channelId=binding.channelId;unmatched.generation=generation;unmatched.address=Iec104Address{65432,1};unmatched.value=true;unmatched.quality.validity=Validity::Good;unmatched.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();
    input->dataReceived(unmatched);QTRY_VERIFY(!service.recoveryCaptureValid());QTRY_VERIFY(!observations.status()["captureActive"].toBool());QVERIFY(!service.observationMonoAvailable());QVERIFY(!service.canRecoveryAnchor());QVERIFY(service.pointSource()->canStream());
    observations.requestPage("retained-v2",stream);QTRY_COMPARE(pages.size(),2);const auto retained=pages[1][1].toJsonObject()["records"].toArray();QVERIFY(!retained.isEmpty());QCOMPARE(retained[0].toObject()["schemaVersion"],QJsonValue(2));const auto retainedBytes=QJsonDocument(retained).toJson(QJsonDocument::Compact);
    QSslServer server;server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));QVERIFY(server.listen(QHostAddress::LocalHost,0));QPointer<QSslSocket> socket;QObject::connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket *>(server.nextPendingConnection());});
    auto hello=handshakeHello();hello.appliedConfigRevision="revision-4";hello.maxBatchBytes=64*1024;hello.supportedValueKinds.insert("singlePoint");hello.capabilities.unite({"capabilityNegotiationV1","recoveryObservationTransportV2","recoveryObservationsV1"});
    auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();welcome["maxBatchBytes"]=64*1024;auto projects=welcome["projects"].toArray();auto registered=projects[0].toObject();registered["expectedConfigRevision"]="revision-4";projects[0]=registered;welcome["projects"]=projects;welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","recoveryObservationTransportV2","recoveryObservationsV1"};
    Scada::ManagedScadaTlsClient client;QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",testTlsConfiguration(directory.path(),"client","localhost"),hello,&service));QTRY_VERIFY(socket);QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QString pointStream;const QStringList expected{"BeginPointSnapshot","PointSnapshotChunk","PointSnapshotCursor","EndPointSnapshot"};
    for(const auto &type:expected){const auto message=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QCOMPARE(message["messageType"].toString(),type);if(type=="BeginPointSnapshot")pointStream=message["streamId"].toString();}
    QVERIFY(!pointStream.isEmpty());
    auto pointAck=[&](const QString &next){return QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DataAck"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId",hello.instanceId},{"configRevision","revision-4"},{"streamId",pointStream},{"streamKind","point"},{"sessionEpoch","7"},{"nextSequence",next},{"level","received"},{"checkpointId",QJsonValue::Null},{"committedConsumers",QJsonArray{}}};};
    socket->write(tlsFrame(PowerComm::ForwardWire::Recovery::encode(pointAck("1"))));QTRY_VERIFY(client.isReady());
    original.current.value=false;QVERIFY(service.runtime().pointStore()->update(original.current,original.propagation));
    namespace R=PowerComm::ForwardWire::Recovery;
    QJsonObject increment,archived;
    for(int i=0;i<8&&(increment.isEmpty()||archived.isEmpty());++i){
        const auto message=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
        if(message["messageType"]==QJsonValue("PointUpdateBatch"))increment=message;
        else {QVERIFY(R::batch(message));QCOMPARE(message["schemaVersion"],QJsonValue(2));archived=message;}
    }
    QVERIFY(!increment.isEmpty());QVERIFY(!archived.isEmpty());
    QCOMPARE(increment["updates"].toArray().first().toObject()["value"].toObject()["value"],QJsonValue(false));
    QCOMPARE(QJsonDocument(archived["records"].toArray()).toJson(QJsonDocument::Compact),retainedBytes);
    socket->write(tlsFrame(R::encode(pointAck("2"))));QTest::qWait(100);QVERIFY(client.isReady());QCOMPARE(socket->state(),QAbstractSocket::ConnectedState);
    const auto matchingPage=[&](const QString &id)->std::optional<QJsonArray>{for(const auto &p:pages)if(p[0].toString()==id)return p[1].toJsonObject()["records"].toArray();return std::nullopt;};
    observations.requestPage("before-archive-ack",stream);QTRY_VERIFY(matchingPage("before-archive-ack"));
    QCOMPARE(QJsonDocument(*matchingPage("before-archive-ack")).toJson(QJsonDocument::Compact),retainedBytes);QCOMPARE(deleted.size(),1);
    const auto end=archived["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1;
    socket->write(tlsFrame(R::encode(R::receipt(archived,"archival-only-checkpoint",end))));QTRY_COMPARE(deleted.size(),2);
    observations.requestPage("after-archive-ack",stream);QTRY_VERIFY(matchingPage("after-archive-ack"));QVERIFY(matchingPage("after-archive-ack")->isEmpty());
    QVERIFY(client.isReady());QCOMPARE(socket->state(),QAbstractSocket::ConnectedState);
    QVERIFY(!service.recoveryCaptureValid());QVERIFY(!service.observationMonoAvailable());QVERIFY(!service.canRecoveryAnchor());client.disconnectFromScada();QVERIFY(service.runtime().stop());
}

void RuntimeTests::observationMonoKeepsProducerAliveDuringRealChannelDisconnect(){
    QTemporaryDir directory;QVERIFY(directory.isValid());QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));const auto port=probe.serverPort();probe.close();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(200,1,false,0);device.start("127.0.0.1",port);
    auto model=project();auto &config=std::get<Iec104ClientConfig>(model.channels[0].config);config.port=port;config.autoReconnect=false;config.automaticGeneralInterrogation=true;
    auto binding=streamBinding(1);binding.channelId={"input"};binding.address=Iec104Address{200,1};PointDefinition point;point.id=binding.pointId;point.name="connection-source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));const auto path=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    PowerCommForwarder::DurableEventQueue events;QSignalSpy eventReady(&events,&PowerCommForwarder::DurableEventQueue::ready);QVERIFY(events.open(directory.filePath("events.db")));QTRY_COMPARE(eventReady.size(),1);QVERIFY(eventReady[0][0].toBool());
    PowerCommForwarder::DurableObservationQueue observations;QSignalSpy ready(&observations,&PowerCommForwarder::DurableObservationQueue::ready),pages(&observations,&PowerCommForwarder::DurableObservationQueue::pageReady),failed(&observations,&PowerCommForwarder::DurableObservationQueue::failed);observations.open(directory.filePath("observations.db"));QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());
    Scada::ManagedConfigService service(5000,path);service.setEventQueue(&events);service.setObservationQueue(&observations);QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1"));QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,5000);QVERIFY(restored[0][0].toBool());QTRY_VERIFY_WITH_TIMEOUT(!service.pointSource()->latest().isEmpty(),5000);QVERIFY(service.canRecoveryAnchor());QVERIFY(service.enableObservationMono());QTRY_VERIFY(service.observationMonoAvailable());const auto stream=observations.status().value("streamId").toString();QTest::qWait(300);
    device.stop();QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Disconnected,3000);QTRY_COMPARE_WITH_TIMEOUT(service.runtime().state(),ProjectRuntimeState::Degraded,3000);QTRY_VERIFY(service.pointSource()->latest().isEmpty());QVERIFY(!service.canRecoveryAnchor());QVERIFY(service.observationMonoAvailable());QTest::qWait(800);QVERIFY(service.observationMonoAvailable());
    observations.requestPage("degraded-proof",stream);QTRY_COMPARE(pages.size(),1);const auto rows=pages[0][1].toJsonObject().value("records").toArray();int disconnectedTicks=0;bool originalTransition=false;
    for(const auto &v:rows){const auto record=v.toObject();QVERIFY(PowerComm::ForwardWire::Recovery::record(record));if(record.value("kind")!=QJsonValue("clockFence")&&record.value("kind")!=QJsonValue("sourceValidity"))continue;const auto proof=record.value("fence").toObject();const auto channels=proof.value("channels").toArray();if(channels[0].toObject().value("state")!=QJsonValue("disconnected"))continue;QCOMPARE(proof.value("nodeState"),QJsonValue("running"));if(record.value("kind")==QJsonValue("sourceValidity"))originalTransition=true;else ++disconnectedTicks;}
    QVERIFY(originalTransition);QVERIFY(disconnectedTicks>=2);QCOMPARE(failed.size(),0);
    // Even on a genuinely disconnected channel an unrepresentable value change
    // is not the Framework's exact local validity projection and must end capture.
    auto unsupported=*service.runtime().pointStore()->value(binding.pointId);unsupported.value=true;
    PropagationContext provenance;provenance.originBindingId=binding.id;provenance.originChannelId=binding.channelId;provenance.originGeneration=service.runtime().channelManager()->statistics(binding.channelId).value().generation;
    QVERIFY(service.runtime().pointStore()->update(unsupported,provenance));QTRY_VERIFY(!service.observationMonoAvailable());QVERIFY(!service.canRecoveryAnchor());QVERIFY(service.runtime().stop());
}


void RuntimeTests::managedProtocolEventsPersistOfflineAndAcknowledgeExactBatch(){
    namespace P=PowerComm::ForwardWire::ProtocolEvents;
    if(!QSslSocket::supportsSsl()||QStandardPaths::findExecutable("openssl").isEmpty())QSKIP("TLS/OpenSSL unavailable");
    QTemporaryDir directory;QVERIFY(makeTestCertificate(directory.path(),"localhost"));QVERIFY(makeTestCertificate(directory.path(),"client"));
    QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));const auto port=probe.serverPort();probe.close();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(200,1,false,0);device.start("127.0.0.1",port);QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),3000);
    auto model=project();auto &config=std::get<Iec104ClientConfig>(model.channels[0].config);config.port=port;config.automaticGeneralInterrogation=true;config.autoReconnect=false;
    auto binding=streamBinding(1);binding.channelId={"input"};binding.address=Iec104Address{200,1};PointDefinition point;point.id=binding.pointId;point.name="protocol-source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);Scada::PrepareConfig prepared;QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));const auto path=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    PowerCommForwarder::DurableProtocolQueue queue;QSignalSpy ready(&queue,&PowerCommForwarder::DurableProtocolQueue::ready);queue.open(directory.filePath("protocol.db"));QTRY_COMPARE(ready.size(),1);QVERIFY(ready[0][0].toBool());
    Scada::ManagedConfigService service(5000,path);service.setProtocolQueue(&queue);QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1"));QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,5000);QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Running,5000);
    device.stop();QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Disconnected,3000);QTRY_VERIFY(queue.status()["count"].toString().toInt()>=5);
    QSslServer server;server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));QVERIFY(server.listen(QHostAddress::LocalHost,0));QPointer<QSslSocket> socket;connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket*>(server.nextPendingConnection());});
    Scada::ManagedScadaTlsClient client;auto h=handshakeHello();h.appliedConfigRevision="revision-4";h.maxBatchBytes=65536;h.capabilities={"capabilityNegotiationV1",P::Capability};
    QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",testTlsConfiguration(directory.path(),"client","localhost"),h,&service));QTRY_VERIFY_WITH_TIMEOUT(socket,5000);QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
    auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();welcome["maxBatchBytes"]=65536;welcome["projects"]=QJsonArray{QJsonObject{{"projectId","project-a"},{"expectedConfigRevision","revision-4"}}};welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1",P::Capability};socket->write(tlsFrame(P::bytes(welcome)));QTRY_VERIFY_WITH_TIMEOUT(client.isReady(),2000);
    auto first=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QVERIFY(P::batch(first));bool initialized=false,disconnected=false;
    for(const auto &v:first["events"].toArray()){const auto e=v.toObject();initialized|=e["kind"]==QJsonValue("initialization");disconnected|=e["phase"]==QJsonValue("disconnected");}
    QVERIFY(initialized);QVERIFY(disconnected);const auto before=queue.status()["count"].toString().toInt();
    auto retry=P::acknowledgement(first);retry["status"]="retry";socket->write(tlsFrame(P::bytes(retry)));
    const auto second=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();QCOMPARE(second["events"],first["events"]);QVERIFY(queue.status()["count"].toString().toInt()>=before);
    socket->write(tlsFrame(P::bytes(P::acknowledgement(second))));QTRY_VERIFY(queue.status()["count"].toString().toInt()<before);
    client.disconnectFromScada();QVERIFY(service.runtime().stop());device.stop();
}

void RuntimeTests::managedChannelStateObservesRealIec104AndHonorsNegotiation_data(){
    QTest::addColumn<bool>("negotiated");QTest::addColumn<bool>("diagnostics");
    QTest::newRow("real-iec104-ready-disconnect-stop-restart")<<true<<false;
    QTest::newRow("real-iec104-network-diagnostics")<<true<<true;
    QTest::newRow("unnegotiated-is-silent")<<false<<false;
}
void RuntimeTests::managedChannelStateObservesRealIec104AndHonorsNegotiation(){
    QFETCH(bool,negotiated);QFETCH(bool,diagnostics);
    if(!QSslSocket::supportsSsl()||QStandardPaths::findExecutable("openssl").isEmpty())QSKIP("TLS/OpenSSL unavailable");
    QTemporaryDir directory;QVERIFY(directory.isValid());QVERIFY(makeTestCertificate(directory.path(),"localhost"));QVERIFY(makeTestCertificate(directory.path(),"client"));
    QTcpServer probe;QVERIFY(probe.listen(QHostAddress::LocalHost,0));const auto port=probe.serverPort();probe.close();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(200,1,false,0);device.start("127.0.0.1",port);
    QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),3000);
    auto model=project();auto &config=std::get<Iec104ClientConfig>(model.channels[0].config);
    config.port=port;config.automaticGeneralInterrogation=false;config.autoReconnect=false;
    auto binding=streamBinding(1);binding.channelId={"input"};binding.address=Iec104Address{200,1};
    PointDefinition point;point.id=binding.pointId;point.name="state-source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(encoded.value()),&prepared));
    const auto path=directory.filePath("applied.json");QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));Scada::ManagedConfigService service(5000,path);
    QSignalSpy restored(&service,&Scada::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1"));QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,5000);QVERIFY(restored[0][0].toBool());
    QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Running,5000);
    const auto originalGeneration=service.runtime().channelManager()->statistics({"input"}).value().generation;
    QSslServer server;server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));QVERIFY(server.listen(QHostAddress::LocalHost,0));QPointer<QSslSocket> socket;
    connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket*>(server.nextPendingConnection());});
    Scada::ManagedScadaTlsClient client;auto hello=handshakeHello();hello.appliedConfigRevision="revision-4";
    hello.capabilities={"capabilityNegotiationV1","channelStateV1","forwardingStateV1","networkDiagnosticsV1"};
    QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",testTlsConfiguration(directory.path(),"client","localhost"),hello,&service));
    QTRY_VERIFY_WITH_TIMEOUT(socket,5000);QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
    auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();welcome["projects"]=QJsonArray{QJsonObject{{"projectId","project-a"},{"expectedConfigRevision","revision-4"}}};
    auto capabilities=negotiated?QJsonArray{"capabilityNegotiationV1","channelStateV1","forwardingStateV1"}:QJsonArray{"capabilityNegotiationV1"};
    if(diagnostics)capabilities.append("networkDiagnosticsV1");welcome["negotiatedCapabilities"]=capabilities;
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));QTRY_VERIFY_WITH_TIMEOUT(client.isReady(),2000);
    if(!negotiated){QTest::qWait(2100);buffer+=socket->readAll();QVERIFY(buffer.isEmpty());client.disconnectFromScada();QVERIFY(service.runtime().stop());device.stop();return;}
    QTimer probeTimer;probeTimer.setInterval(2000);
    auto sendChannelProbe=[&]{if(!socket||!client.isReady())return;const QJsonObject query{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateRequest"},
        {"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","7"},{"configRevision","revision-4"},
        {"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)}};
        socket->write(tlsFrame(QJsonDocument(query).toJson(QJsonDocument::Compact)));};
    connect(&probeTimer,&QTimer::timeout,&server,sendChannelProbe);probeTimer.start();sendChannelProbe();
    quint64 lastSequence=0;
    const auto sample=[&](const QString &state){
        QJsonObject result;
        for(int attempt=0;attempt<4;++attempt){
            const auto payload=takeTlsFrame(socket,&buffer);const auto o=QJsonDocument::fromJson(payload).object();
            if(!PowerComm::ForwardWire::validChannelStateBatch(o))return QJsonObject{};
            if(o["sequence"].toString().toULongLong()<=lastSequence)return QJsonObject{};
            lastSequence=o["sequence"].toString().toULongLong();
            if(o["channels"].toArray()[0].toObject()["state"]==QJsonValue(state)){result=o;break;}
        }return result;
    };
    const auto first=sample("running");QVERIFY(!first.isEmpty());QCOMPARE(first["channels"].toArray().size(),1);
    const auto telemetry=first["runtimeStatistics"].toArray();QVERIFY(!telemetry.isEmpty());
    QCOMPARE(telemetry[0].toObject().contains("network"),diagnostics);
    if(diagnostics){const auto network=telemetry[0].toObject()["network"].toObject();QCOMPARE(network["protocol"],QJsonValue("iec104"));QCOMPARE(network["role"],QJsonValue("client"));QCOMPARE(network.size(),11);}
    QCOMPARE(first["channels"].toArray()[0].toObject()["generation"],QJsonValue(QString::number(originalGeneration)));
    device.stop();QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Disconnected,3000);QVERIFY(!sample("disconnected").isEmpty());
    QVERIFY(service.runtime().channelManager()->stop({"input"}));QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Stopped,3000);QVERIFY(!sample("stopped").isEmpty());
    // The device listener starts asynchronously. This client intentionally has
    // autoReconnect=false: starting it before bind completes tests a refused
    // connection, rather than the channel's explicit stop/start generation.
    QTRY_VERIFY_WITH_TIMEOUT(!device.isRunning(),3000);
    device.start("127.0.0.1",port);QTRY_VERIFY_WITH_TIMEOUT(device.isRunning(),3000);
    QVERIFY(service.runtime().channelManager()->start({"input"}));QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state({"input"}),ChannelState::Running,5000);
    const auto recovered=sample("running");QVERIFY(!recovered.isEmpty());QVERIFY(recovered["channels"].toArray()[0].toObject()["generation"].toString().toULongLong()>originalGeneration);
    QCOMPARE(service.actualRevision(),QString("revision-4"));client.disconnectFromScada();QVERIFY(service.runtime().stop());device.stop();
}
void RuntimeTests::managedTlsRecoverySessionOnlyAnswersStateQueries()
{
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(makeTestCertificate(directory.path(),QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(),QStringLiteral("client")));
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(preparePayload(),&prepared));
    const QString path=directory.filePath("applied.json");
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    PowerCommForwarder::DurableProtocolQueue protocolQueue;QSignalSpy protocolReady(&protocolQueue,&PowerCommForwarder::DurableProtocolQueue::ready);protocolQueue.open(directory.filePath("protocol.db"));QTRY_COMPARE(protocolReady.size(),1);QVERIFY(protocolReady[0][0].toBool());
    Scada::ManagedConfigService service(1000,path);service.setProtocolQueue(&protocolQueue);
    QVERIFY(service.restore(u"node-1",std::make_shared<SimulatedFactory>()));
    QTRY_COMPARE_WITH_TIMEOUT(service.actualRevision(),QStringLiteral("revision-4"),2000);
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));
    QVERIFY(server.listen(QHostAddress::LocalHost,0));
    QPointer<QSslSocket> socket;
    connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&] {
        socket=qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    Scada::ManagedScadaTlsClient client;
    auto hello=handshakeHello();hello.appliedConfigRevision="revision-4";hello.capabilities.unite({"configStateQuery","capabilityNegotiationV1","protocolEventsV1"});
    QSignalSpy admitted(&client,&Scada::ManagedScadaTlsClient::admitted);
    QSignalSpy disconnected(&client,&Scada::ManagedScadaTlsClient::disconnected);
    QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",
        testTlsConfiguration(directory.path(),"client","localhost"),hello,&service));
    QTRY_VERIFY_WITH_TIMEOUT(socket,5000);
    QByteArray buffer;QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
    auto recoveryWelcome=QJsonDocument::fromJson(encodedWelcome()).object();recoveryWelcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","protocolEventsV1"};
    socket->write(tlsFrame(QJsonDocument(recoveryWelcome).toJson(QJsonDocument::Compact))); // No committed baseline: protocol diagnostics also stay queued.
    QTRY_COMPARE_WITH_TIMEOUT(admitted.size(),1,2000);
    QTest::qWait(600);
    buffer+=socket->readAll();QVERIFY(buffer.isEmpty()); // No data snapshot is allowed in recovery mode.
    const QJsonObject query{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","QueryConfigState"},
        {"requestId","query-1"},{"projectId","project-a"},{"nodeId","node-1"},
        {"instanceId","instance-1"},{"sessionEpoch","7"}};
    socket->write(tlsFrame(QJsonDocument(query).toJson(QJsonDocument::Compact)));
    const auto response=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
    QCOMPARE(response.value("state"),QJsonValue("committed"));
    QCOMPARE(response.value("publicationId"),QJsonValue("publication-1"));
    socket->write(tlsFrame(preparePayload()));
    QTRY_COMPARE_WITH_TIMEOUT(disconnected.size(),1,2000);
    QCOMPARE(service.actualRevision(),QStringLiteral("revision-4"));
    QCOMPARE(service.runtime().state(),ProjectRuntimeState::Running);
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::configRejectsInvalidDigestAndStaleSession()
{
    const QByteArray prepare = preparePayload();
    QJsonObject tampered = QJsonDocument::fromJson(prepare).object();
    tampered.insert(QStringLiteral("modelSha256"), QString(64, QLatin1Char('0')));
    Scada::PrepareConfig decoded;
    QVERIFY(!Scada::ConfigPublicationCodec::decodePrepare(
        QJsonDocument(tampered).toJson(QJsonDocument::Compact), &decoded));

    Scada::ManagedConfigService service;
    QByteArray result;
    auto wrongSession = configWelcome();
    wrongSession.sessionEpoch = 8;
    QVERIFY(service.prepare(prepare, wrongSession, &result,
                            std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("STALE_SESSION")));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Empty);
    auto wrongBaseline = configWelcome();
    wrongBaseline.expectedConfigRevisions.insert(QStringLiteral("project-a"),
                                                 QStringLiteral("revision-old"));
    QVERIFY(service.prepare(prepare, wrongBaseline, &result,
                            std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("REVISION_CONFLICT")));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Empty);
    QVERIFY(service.prepare(prepare, configWelcome(), &result,
                            std::make_shared<SimulatedFactory>()));
    QSignalSpy staleReplies(&service, &Scada::ManagedConfigService::resultReady);
    QVERIFY(service.activate(activatePayload(prepare), wrongBaseline));
    QCOMPARE(staleReplies.size(), 1);
    QCOMPARE(QJsonDocument::fromJson(staleReplies[0][0].toByteArray()).object()
                 .value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("NOT_PREPARED")));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Ready);
    QSignalSpy replies(&service, &Scada::ManagedConfigService::resultReady);
    QJsonObject activation = QJsonDocument::fromJson(activatePayload(prepare)).object();
    activation.insert(QStringLiteral("publicationId"), QStringLiteral("publication-2"));
    QVERIFY(service.activate(QJsonDocument(activation).toJson(QJsonDocument::Compact),
                             configWelcome()));
    QCOMPARE(replies.size(), 1);
    QCOMPARE(QJsonDocument::fromJson(replies[0][0].toByteArray()).object()
                 .value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("NOT_PREPARED")));
    QVERIFY(service.actualRevision().isEmpty());
    Scada::ManagedConfigService invalidProject;
    const QByteArray invalid = preparePayload(QByteArrayLiteral("{}"));
    QVERIFY(invalidProject.prepare(invalid, configWelcome(), &result,
                                   std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("INVALID_CONFIG")));
    QCOMPARE(invalidProject.runtime().state(), ProjectRuntimeState::Empty);
    QJsonObject unsupported = QJsonDocument::fromJson(prepare).object();
    unsupported.insert(QStringLiteral("requiredCapabilities"),
                       QJsonArray{QStringLiteral("resourceBundle")});
    Scada::ManagedConfigService unsupportedService;
    QVERIFY(unsupportedService.prepare(
        QJsonDocument(unsupported).toJson(QJsonDocument::Compact),
        configWelcome(), &result, std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("UNSUPPORTED_OPERATION")));
    QCOMPARE(unsupportedService.runtime().state(), ProjectRuntimeState::Empty);
    QJsonObject resourceProject;
    resourceProject.insert(QStringLiteral("schemaVersion"), 6);
    resourceProject.insert(QStringLiteral("iec61850Resources"), QJsonArray{});
    Scada::ManagedConfigService unsupportedResources;
    QVERIFY(unsupportedResources.prepare(preparePayload(QJsonDocument(resourceProject).toJson(QJsonDocument::Compact)),
        configWelcome(), &result, std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("errorCode")),
             QJsonValue(QStringLiteral("UNSUPPORTED_OPERATION")));
    QCOMPARE(unsupportedResources.runtime().state(), ProjectRuntimeState::Empty);
    unsupported.insert(QStringLiteral("changeScope"), QStringLiteral("partial"));
    QVERIFY(!Scada::ConfigPublicationCodec::decodePrepare(
        QJsonDocument(unsupported).toJson(QJsonDocument::Compact), &decoded));
}

void RuntimeTests::configRequiresNegotiatedProtocolExtensions(){
    for(const auto &capability:{QStringLiteral("controlProtocolSceneV1"),QStringLiteral("controlAutomaticProtocolV1"),
        QStringLiteral("controlProtocolJournalQueryV1"),QStringLiteral("controlProtocolReleaseV1"),QStringLiteral("derivedPointInputV1")}){
        auto request=QJsonDocument::fromJson(preparePayload()).object();request["requiredCapabilities"]=QJsonArray{capability};
        const auto payload=QJsonDocument(request).toJson(QJsonDocument::Compact);
        for(int negotiated=0;negotiated<2;++negotiated)for(int declared=0;declared<2;++declared){
            auto welcome=configWelcome();if(negotiated)welcome.negotiatedCapabilities={"capabilityNegotiationV1",capability};
            const QSet<QString> supported=declared?QSet<QString>{capability}:QSet<QString>{};
            Scada::ManagedConfigService service;QByteArray result;
            QVERIFY(service.prepare(payload,welcome,&result,std::make_shared<SimulatedFactory>(),supported));
            const auto response=QJsonDocument::fromJson(result).object();
            if(negotiated&&declared){QCOMPARE(response["phase"],QJsonValue("prepared"));QCOMPARE(service.runtime().state(),ProjectRuntimeState::Ready);}
            else {QCOMPARE(response["errorCode"],QJsonValue("UNSUPPORTED_OPERATION"));QCOMPARE(service.runtime().state(),ProjectRuntimeState::Empty);}
        }
    }
}

void RuntimeTests::nonRetryingOrInitializingInputStillTimesOut()
{
    for(int scenario=0;scenario<2;++scenario){
        auto model=project();model.channels[0].requestQueue.readyTimeoutMs=100;
        auto &config=std::get<Iec104ClientConfig>(model.channels[0].config);config.autoReconnect=scenario==1;
        auto factory=std::make_shared<SimulatedFactory>();factory->initialStates.insert("input",scenario==0?ChannelState::Disconnected:ChannelState::Initializing);
        ChannelManager manager;QVERIFY(manager.configure(model,{},factory));
        QSignalSpy states(&manager,&ChannelManager::channelStateChanged);QVERIFY(manager.start());
        QTRY_VERIFY_WITH_TIMEOUT([&states]{for(const auto &row:states)if(qvariant_cast<ChannelStateSnapshot>(row[0]).state==ChannelState::Error)return true;return false;}(),2000);
        QVERIFY(manager.stop());
    }
}

void RuntimeTests::offlineIec104InputRetriesPastStartupDeadline()
{
    QTcpServer sourcePort,outputPort;QVERIFY(sourcePort.listen(QHostAddress::LocalHost,0));
    QVERIFY(outputPort.listen(QHostAddress::LocalHost,0));const auto source=sourcePort.serverPort(),output=outputPort.serverPort();
    sourcePort.close();outputPort.close();
    auto model=project();auto &input=std::get<Iec104ClientConfig>(model.channels[0].config);
    input.port=source;input.autoReconnect=true;input.reconnectIntervalMs=100;input.automaticGeneralInterrogation=false;
    model.channels[0].requestQueue.readyTimeoutMs=300;
    ChannelDefinition listener;listener.id={"output"};listener.name="output";listener.protocol=ProtocolKind::Iec104;
    listener.role=ChannelRole::Server;Iec104ServerConfig server;server.listenAddress="127.0.0.1";server.port=output;listener.config=server;
    model.channels.append(listener);const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);
    QTemporaryDir directory;QVERIFY(directory.isValid());Scada::ManagedConfigService service(3000,directory.filePath("applied.json"));
    const auto prepare=preparePayload(encoded.value());QByteArray result;QVERIFY(service.prepare(prepare,configWelcome(),&result));
    QSignalSpy replies(&service,&Scada::ManagedConfigService::resultReady);QVERIFY(service.activate(activatePayload(prepare),configWelcome()));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,5000);QCOMPARE(QJsonDocument::fromJson(replies[0][0].toByteArray()).object()["phase"],QJsonValue("applied"));
    QTest::qWait(1200);QCOMPARE(service.runtime().state(),ProjectRuntimeState::Degraded);
    QCOMPARE(service.runtime().channelManager()->state({"output"}),ChannelState::Running);
    QVERIFY(service.runtime().channelManager()->state({"input"})!=ChannelState::Error);
    PowerComm::Iec104::Iec104Server device;device.start("127.0.0.1",source,1);
    QTRY_COMPARE_WITH_TIMEOUT(service.runtime().state(),ProjectRuntimeState::Running,8000);
    QVERIFY(service.runtime().stop());QTRY_COMPARE_WITH_TIMEOUT(service.runtime().state(),ProjectRuntimeState::Stopped,5000);device.stop();
}

void RuntimeTests::disconnectedInputCanActivateAndRestoreWithoutAcceptingFailedOutput()
{
    QTemporaryDir directory; QVERIFY(directory.isValid());
    auto model=project();model.channelFailurePolicy=ChannelFailurePolicy::IsolateChannel;
    ChannelDefinition output;output.id={QStringLiteral("output")};output.name=QStringLiteral("104 output");
    output.protocol=ProtocolKind::Iec104;output.role=ChannelRole::Server;output.config=Iec104ServerConfig{};
    model.channels.append(output);
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);
    const auto prepare=preparePayload(encoded.value());const auto path=directory.filePath("applied.json");
    auto factory=std::make_shared<SimulatedFactory>();factory->initialStates.insert("input",ChannelState::Disconnected);
    {
        Scada::ManagedConfigService service(2000,path);QByteArray result;
        QVERIFY(service.prepare(prepare,configWelcome(),&result,factory));
        QSignalSpy replies(&service,&Scada::ManagedConfigService::resultReady);
        QVERIFY(service.activate(activatePayload(prepare),configWelcome()));
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,3000);
        QCOMPARE(QJsonDocument::fromJson(replies[0][0].toByteArray()).object()["phase"],QJsonValue("applied"));
        QCOMPARE(service.actualRevision(),QStringLiteral("revision-4"));
        QCOMPARE(service.runtime().state(),ProjectRuntimeState::Degraded);
        QCOMPARE(service.runtime().channelManager()->state({"output"}),ChannelState::Running);
        QVERIFY(QFile::exists(path));
        const auto query=QJsonDocument(QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","QueryConfigState"},
            {"requestId","offline-check"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","7"}}).toJson(QJsonDocument::Compact);
        QByteArray response;QVERIFY(service.configStateResponse(query,configWelcome(),&response));
        QCOMPARE(QJsonDocument::fromJson(response).object()["state"],QJsonValue("committed"));
        factory->endpoints.value("input")->setChannelState(ChannelState::Running);
        QTRY_COMPARE(service.runtime().state(),ProjectRuntimeState::Running);
        QVERIFY(service.runtime().stop());QTRY_COMPARE(service.runtime().state(),ProjectRuntimeState::Stopped);
    }
    {
        auto offline=std::make_shared<SimulatedFactory>();offline->initialStates.insert("input",ChannelState::Disconnected);
        Scada::ManagedConfigService restored(2000,path);QSignalSpy done(&restored,&Scada::ManagedConfigService::restored);
        QVERIFY(restored.restore(u"node-1",offline));QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,3000);
        QVERIFY(done[0][0].toBool());QCOMPARE(restored.actualRevision(),QStringLiteral("revision-4"));
        QCOMPARE(restored.runtime().state(),ProjectRuntimeState::Degraded);
        QVERIFY(restored.runtime().stop());QTRY_COMPARE(restored.runtime().state(),ProjectRuntimeState::Stopped);
    }
    for(int scenario=0;scenario<2;++scenario){
        auto failed=std::make_shared<SimulatedFactory>();failed->initialStates.insert("input",ChannelState::Disconnected);
        auto rejectedModel=model;
        if(scenario==0)failed->initialStates.insert("output",ChannelState::Error);
        else std::get<Iec104ClientConfig>(rejectedModel.channels[0].config).autoReconnect=false;
        const auto rejectedBytes=ProjectModelJsonCodec::encode(rejectedModel);QVERIFY(rejectedBytes);
        const auto rejectedPrepare=preparePayload(rejectedBytes.value());
        const auto failedPath=directory.filePath(QString("failed-%1.json").arg(scenario));Scada::ManagedConfigService service(100,failedPath);QByteArray result;
        QVERIFY(service.prepare(rejectedPrepare,configWelcome(),&result,failed));QSignalSpy replies(&service,&Scada::ManagedConfigService::resultReady);
        QVERIFY(service.activate(activatePayload(rejectedPrepare),configWelcome()));QTRY_COMPARE_WITH_TIMEOUT(replies.size(),1,3000);
        QCOMPARE(QJsonDocument::fromJson(replies[0][0].toByteArray()).object()["phase"],QJsonValue("actualUnknown"));
        QVERIFY(service.actualRevision().isEmpty());QVERIFY(!QFile::exists(failedPath));
    }
}

void RuntimeTests::activationTimeoutDoesNotClaimApplied()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString snapshotPath = directory.filePath(QStringLiteral("applied.json"));
    Scada::ManagedConfigService service(25, snapshotPath);
    const QByteArray prepare = preparePayload();
    QByteArray result;
    auto factory = std::make_shared<SimulatedFactory>();
    factory->ready = false;
    QVERIFY(service.prepare(prepare, configWelcome(), &result, factory));
    QSignalSpy replies(&service, &Scada::ManagedConfigService::resultReady);
    QVERIFY(service.activate(activatePayload(prepare), configWelcome()));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 2000);
    const auto unknown = QJsonDocument::fromJson(replies[0][0].toByteArray()).object();
    QCOMPARE(unknown.value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("actualUnknown")));
    QVERIFY(unknown.value(QStringLiteral("actualRevision")).isNull());
    QVERIFY(service.actualRevision().isEmpty());
    QVERIFY(!QFile::exists(snapshotPath));
    QTRY_COMPARE(service.runtime().state(),ProjectRuntimeState::Stopped);
    auto welcome=configWelcome();welcome.negotiatedCapabilities.insert("configEmptyStateV1");
    const auto query=QJsonDocument(QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","QueryConfigState"},
        {"requestId","empty-check"},{"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"sessionEpoch","7"}}).toJson(QJsonDocument::Compact);
    QByteArray response;QVERIFY(service.configStateResponse(query,welcome,&response));
    QCOMPARE(QJsonDocument::fromJson(response).object()["state"],QJsonValue("empty"));
    // A new explicitly confirmed attempt is possible; the failed candidate is not replayed.
    QVERIFY(service.prepare(prepare,welcome,&result,std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object()["phase"],QJsonValue("prepared"));
    QVERIFY(service.activate(activatePayload(prepare),welcome));
    QTRY_COMPARE(service.actualRevision(),QStringLiteral("revision-4"));
    QVERIFY(service.runtime().stop());

}


void RuntimeTests::replacementFailureRestoresCommittedSnapshot()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("applied.json");
    Scada::ManagedConfigService service(100, path);
    const auto first = preparePayload();
    QByteArray result;
    QVERIFY(service.prepare(first, configWelcome(), &result, std::make_shared<SimulatedFactory>()));
    QSignalSpy replies(&service, &Scada::ManagedConfigService::resultReady);
    QVERIFY(service.activate(activatePayload(first), configWelcome()));
    QTRY_COMPARE(replies.size(), 1);
    auto second = QJsonDocument::fromJson(first).object();
    second.insert("publicationId", "publication-next");second.insert("configRevision", "revision-5");
    second.insert("expectedActualRevision", "revision-4");
    auto welcome = configWelcome();welcome.expectedConfigRevisions["project-a"] = "revision-4";
    auto stalled = std::make_shared<SimulatedFactory>();stalled->ready = false;
    const auto bytes = QJsonDocument(second).toJson(QJsonDocument::Compact);
    QVERIFY(service.prepare(bytes, welcome, &result, stalled));
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-4"));
    QVERIFY(service.activate(activatePayload(bytes), welcome));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 3000);
    QCOMPARE(QJsonDocument::fromJson(replies[1][0].toByteArray()).object().value("phase"), QJsonValue("failed"));
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-4"));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Running);
    Scada::ManagedConfigSnapshot saved;
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).load(&saved));
    QCOMPARE(saved.configRevision, QStringLiteral("revision-4"));
    service.revokeSession();
    QVERIFY(service.prepare(bytes, welcome, &result, std::make_shared<SimulatedFactory>()));
    QVERIFY(service.activate(activatePayload(bytes), welcome));
    service.revokeSession(); // loss of reply must not interrupt the accepted local transaction
    QTRY_COMPARE_WITH_TIMEOUT(service.actualRevision(), QStringLiteral("revision-5"), 3000);
}

void RuntimeTests::largeSinglePrepareCrossesFormerFrameLimit()
{
    using namespace powercommscada::integration::forward_;
    QByteArray model(50 * 1024 * 1024, ' ');
    model[0] = '{'; model[1] = '}';
    ForwardConfigContext context{QStringLiteral("project-a"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), 7, QStringLiteral("publication-1"),
        QStringLiteral("revision-4"), QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex()};
    const PrepareForwardConfig request{context, {}, QStringLiteral("user-1"), {}, model};
    QByteArray payload;
    QVERIFY(ForwardConfigCodec::encodePrepare(request, &payload));
    QVERIFY(payload.size() > 64 * 1024 * 1024);
    Scada::PrepareConfig decoded;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(payload, &decoded));
    QCOMPARE(decoded.projectModelJson, model);
    Scada::ManagedConfigService service;
    QByteArray result;QString diagnostic;
    QVERIFY(!service.prepare(payload, configWelcome(), &result, {}, {}, &diagnostic));
    QCOMPARE(diagnostic, QStringLiteral("LARGE_SINGLE_MODEL_NOT_NEGOTIATED"));
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const Scada::ManagedConfigSnapshotStore store(directory.filePath("large-snapshot.json"));
    QVERIFY(store.save(decoded));
    Scada::ManagedConfigSnapshot snapshot;
    QVERIFY(store.load(&snapshot));
    QCOMPARE(snapshot.projectModelJson, model);
}

void RuntimeTests::configMatchesScadaWireExamples()
{
#ifdef SCADA_FORWARD_CONTRACT_DIR
    const QString base = QStringLiteral(SCADA_FORWARD_CONTRACT_DIR "/examples/");
    auto read = [&](QStringView name) {
        QFile file(base + name.toString() + QStringLiteral(".json"));
        if (!file.open(QIODevice::ReadOnly)) return QByteArray{};
        return file.readAll();
    };
    Scada::PrepareConfig prepare;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(
        read(u"prepare-config"), &prepare));
    QCOMPARE(prepare.projectModelJson, QByteArrayLiteral("{}"));
    Scada::ActivateConfig activate;
    QVERIFY(Scada::ConfigPublicationCodec::decodeActivate(
        read(u"activate-config"), &activate));
    QVERIFY(Scada::ConfigPublicationCodec::samePublication(
        prepare.context, activate.context));
    QByteArray encoded;
    QVERIFY(Scada::ConfigPublicationCodec::encodeResult(
        {prepare.context, Scada::ConfigPhase::Prepared, {}, {}}, &encoded));
    QCOMPARE(QJsonDocument::fromJson(encoded),
             QJsonDocument::fromJson(read(u"config-result-prepared")));
    QVERIFY(Scada::ConfigPublicationCodec::encodeResult(
        {prepare.context, Scada::ConfigPhase::Applied,
         QStringLiteral("revision-4"), {}}, &encoded));
    QCOMPARE(QJsonDocument::fromJson(encoded),
             QJsonDocument::fromJson(read(u"config-result-applied")));
#else
    QFAIL("Forward contract directory was not supplied by the product build");
#endif
}

void RuntimeTests::appliedSnapshotRestoresOnlyAfterRuntimeRunning()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("applied.json"));
    const QByteArray prepare = preparePayload();
    {
        Scada::ManagedConfigService service(1000, path);
        QByteArray result;
        QVERIFY(service.prepare(prepare, configWelcome(), &result,
                                std::make_shared<SimulatedFactory>()));
        QVERIFY(!QFile::exists(path));
        QSignalSpy replies(&service, &Scada::ManagedConfigService::resultReady);
        QVERIFY(service.activate(activatePayload(prepare), configWelcome()));
        QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 2000);
        QCOMPARE(QJsonDocument::fromJson(replies[0][0].toByteArray()).object()
                     .value(QStringLiteral("phase")), QJsonValue(QStringLiteral("applied")));
        QVERIFY(QFile::exists(path));
        QVERIFY(service.runtime().stop());
    }
    Scada::ManagedConfigService restored(1000, path);
    QVERIFY(restored.actualRevision().isEmpty());
    QSignalSpy restoration(&restored, &Scada::ManagedConfigService::restored);
    QVERIFY(restored.restore(u"node-1", std::make_shared<SimulatedFactory>()));
    QTRY_COMPARE_WITH_TIMEOUT(restoration.size(), 1, 2000);
    QCOMPARE(restoration[0][0].toBool(), true);
    QCOMPARE(restored.runtime().state(), ProjectRuntimeState::Running);
    QCOMPARE(restored.actualRevision(), QStringLiteral("revision-4"));
    QVERIFY(restored.runtime().stop());
}

void RuntimeTests::corruptOrUnwritableSnapshotNeverReportsApplied()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QByteArray prepare = preparePayload();
    const QString missingParent = directory.filePath(
        QStringLiteral("missing/applied.json"));
    Scada::ManagedConfigService unwritable(1000, missingParent);
    QByteArray result;
    QVERIFY(unwritable.prepare(prepare, configWelcome(), &result,
                               std::make_shared<SimulatedFactory>()));
    QSignalSpy replies(&unwritable, &Scada::ManagedConfigService::resultReady);
    QVERIFY(unwritable.activate(activatePayload(prepare), configWelcome()));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 2000);
    QCOMPARE(QJsonDocument::fromJson(replies[0][0].toByteArray()).object()
                 .value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("actualUnknown")));
    QVERIFY(unwritable.actualRevision().isEmpty());

    const QString path = directory.filePath(QStringLiteral("corrupt.json"));
    Scada::PrepareConfig decoded;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(prepare, &decoded));
    Scada::ManagedConfigSnapshotStore store(path);
    QVERIFY(store.save(decoded));
    Scada::ManagedConfigService wrongNode(1000, path);
    QVERIFY(!wrongNode.restore(u"node-2", std::make_shared<SimulatedFactory>()));
    QVERIFY(wrongNode.actualRevision().isEmpty());
    QCOMPARE(wrongNode.runtime().state(), ProjectRuntimeState::Empty);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
    object.insert(QStringLiteral("configRevision"), QStringLiteral("revision-5"));
    file.resize(0);
    QCOMPARE(file.write(QJsonDocument(object).toJson(QJsonDocument::Compact)),
             QJsonDocument(object).toJson(QJsonDocument::Compact).size());
    file.close();
    Scada::ManagedConfigService corrupted(1000, path);
    QVERIFY(!corrupted.restore(u"node-1", std::make_shared<SimulatedFactory>()));
    QVERIFY(corrupted.actualRevision().isEmpty());
    QCOMPARE(corrupted.runtime().state(), ProjectRuntimeState::Empty);
    QVERIFY(corrupted.prepare(prepare, configWelcome(), &result,
                              std::make_shared<SimulatedFactory>()));
    QCOMPARE(QJsonDocument::fromJson(result).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("actualUnknown")));
}

void RuntimeTests::processRestoresAppliedManagedSnapshot()
{
#ifdef Q_OS_UNIX
    QTcpServer portProbe;
    QVERIFY(portProbe.listen(QHostAddress::LocalHost, 0));
    const quint16 port = portProbe.serverPort();
    portProbe.close();
    auto model = project();
    model.channels[0].role = ChannelRole::Server;
    Iec104ServerConfig config;
    config.listenAddress = QStringLiteral("127.0.0.1");
    config.port = port;
    model.channels[0].config = config;
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    Scada::PrepareConfig prepared;
    QVERIFY(Scada::ConfigPublicationCodec::decodePrepare(
        preparePayload(encoded.value()), &prepared));
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("applied.json"));
    QVERIFY(Scada::ManagedConfigSnapshotStore(path).save(prepared));
    QProcess migration;
    migration.start(QStringLiteral(FORWARDER_EXECUTABLE),
                    {QStringLiteral("--authority-action"),QStringLiteral("migrate-managed"),
                     QStringLiteral("--data-dir"),directory.path(),
                     QStringLiteral("--managed-snapshot"),path,
                     QStringLiteral("--managed-node-id"),QStringLiteral("node-1"),
                     QStringLiteral("--managed-authority-id"),QStringLiteral("scada-test"),
                     QStringLiteral("--authority-expected-generation"),QStringLiteral("0"),
                     QStringLiteral("--authority-actor"),QStringLiteral("test"),
                     QStringLiteral("--authority-reason"),QStringLiteral("Adopt the generated legacy fixture")});
    QVERIFY(migration.waitForFinished(5000));
    QCOMPARE(migration.exitCode(),0);
    QProcess process;
    process.start(QStringLiteral(FORWARDER_EXECUTABLE),
                  {QStringLiteral("--managed-snapshot"), path,
                   QStringLiteral("--managed-node-id"), QStringLiteral("node-1"),
                   QStringLiteral("--managed-authority-id"),QStringLiteral("scada-test")});
    QVERIFY(process.waitForStarted(5000));
    QByteArray output;
    for (int i = 0; i < 50
         && !output.contains("Managed runtime restored at revision"); ++i) {
        process.waitForReadyRead(100);
        output += process.readAllStandardError();
    }
    QVERIFY2(output.contains("Managed runtime restored at revision revision-4"),
             output.constData());
    QVERIFY(output.contains("Observation retention budget records=65536"));
    QVERIFY(output.contains("encodedBytes=67108864"));
    process.terminate();
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitCode(), 0);
#endif
}

void RuntimeTests::managedIec104ControlInventoryLoadsOnlyAfterCommit_data()
{
    QTest::addColumn<bool>("realListener");
    QTest::addColumn<int>("inventoryCount");
    QTest::newRow("activation-rollback-and-restore") << false << 1;
    QTest::newRow("native-iec104-listener-does-not-grant-commands") << true << 2;
    QTest::newRow("8192-routes-activate-and-restore") << false << 8192;
}

void RuntimeTests::managedIec104ControlInventoryLoadsOnlyAfterCommit()
{
    QFETCH(bool,realListener);
    QFETCH(int,inventoryCount);
    using namespace PowerComm::ForwardWire;
    using namespace powercommscada::integration::forward_;
    QTemporaryDir directory; QVERIFY(directory.isValid());
    const auto path=directory.filePath("managed.json");
    quint16 devicePort=2404,upstreamPort=12404;
    PowerComm::Iec104::Iec104Server device;
    QSignalSpy downstream(&device,&PowerComm::Iec104::Iec104Server::commandReceived);
    if(realListener){
        QTcpServer devicePortReservation,upstreamPortReservation;
        QVERIFY(devicePortReservation.listen(QHostAddress::LocalHost,0));
        QVERIFY(upstreamPortReservation.listen(QHostAddress::LocalHost,0));
        devicePort=devicePortReservation.serverPort();upstreamPort=upstreamPortReservation.serverPort();
        devicePortReservation.close();
        device.setPointValue(1,1,false,0);
        device.setPointValue(2,PointType::YC,false,0);
        device.setTypedCommandMapping(200,45,1,1,false);
        device.setTypedCommandMapping(201,50,2,13,false);
        device.start("127.0.0.1",devicePort);
        QTRY_VERIFY(device.isRunning());
    }
    RuntimeModelSource source; source.projectId="project-a";
    RuntimeIec104ChannelSource input;
    input.channelId="input";input.name="input";input.nodeId="node-1";input.protocolId="iec104";
    input.enabled=true;input.configured=true;input.acquisitionRole=true;
    input.remoteAddress="127.0.0.1";input.port=devicePort;input.commonAddress=1;input.stationTimeZone="UTC";
    source.channels.append(input);
    RuntimePointSource point;point.pointId="point-1";point.name="Input";point.type=RuntimePointType::SinglePoint;
    point.inputs.append({"binding-1","input",1,1,true});source.points.append(point);
    const QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node-1"},
        {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
        {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
        {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",upstreamPort},{"commonAddress",11},
            {"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},
            {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
    const QJsonObject mapping{{"mappingId","data-map"},{"destinationId","upstream"},{"sourcePointId",point.pointId},
        {"sourceKind","acquired"},{"enabled",true},{"operation","direct"},{"scale",1},{"offset",0},
        {"iec104Address",QJsonObject{{"ioa",1},{"typeId",1}}}};
    source.forwardingConfigurationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-a"},
        {"destinations",QJsonArray{destination}},{"mappings",QJsonArray{mapping}}}).toJson(QJsonDocument::Compact);
    QString error;
    auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source,u"revision-4",1,u"node-1",nullptr,&error);
    QVERIFY2(bundle,qPrintable(error));
    QJsonObject row{{"destinationId","upstream"},{"targetId","control-1"},{"action","close"},
        {"upstreamCa",11},{"upstreamIoa",100},{"channelId","input"},{"downstreamCa",1},{"downstreamIoa",200},
        {"downstreamMode","direct"}};
    auto analog=row;
    analog["targetId"]="control-2";analog["action"]="setpoint";
    analog["upstreamIoa"]=101;analog["downstreamIoa"]=201;
    QJsonArray inventory{row};
    if(realListener)inventory.append(analog);
    else for(int i=1;i<inventoryCount;++i){
        auto next=row;next["upstreamIoa"]=100+i;
        next["targetId"]=QString("target-%1").arg(i,55,10,QChar('0'));
        next["downstreamIoa"]=200+(i%2048);
        inventory.append(next);
    }
    bundle->manifest.iec104ControlInventory={{"schemaVersion",1},{"rows",inventory}};
    const QSet<QString> caps{"runtimeBundleV1","partitionedPointStreamV1","pointSnapshotCompactV2","iec104ControlInventoryV1"};
    Scada::PrepareConfig metadata;
    const auto context=[&](const RuntimeBundle &artifact){
        return Scada::ConfigContext{"project-a","node-1","instance-1",7,"publication-1","revision-4",
            QCryptographicHash::hash(encodeRuntimeBundleManifest(artifact.manifest),QCryptographicHash::Sha256).toHex()};
    };
    metadata.context=context(*bundle);metadata.initiatedBy="tester";metadata.requiredCapabilities=caps;
    auto welcome=configWelcome();welcome.negotiatedCapabilities.unite(caps);
    const auto factory=realListener?std::shared_ptr<SimulatedFactory>{}:std::make_shared<SimulatedFactory>();
    const auto encodeActivation=[](const Scada::ConfigContext &c,QByteArray *out){
        const ForwardConfigContext wire{c.projectId,c.nodeId,c.instanceId,c.sessionEpoch,c.publicationId,c.configRevision,c.modelSha256};
        return ForwardConfigCodec::encodeActivate(wire,out);
    };
    {
        Scada::ManagedConfigService service(5000,path);
        QByteArray result;
        auto unsupported=welcome;unsupported.negotiatedCapabilities.remove("iec104ControlInventoryV1");
        QVERIFY(service.prepareBundle(metadata,*bundle,unsupported,&result,factory,caps,&error));
        QCOMPARE(QJsonDocument::fromJson(result).object()["errorCode"].toString(),QString("UNSUPPORTED_OPERATION"));
        auto wrong=*bundle; row["downstreamCa"]=2;
        wrong.manifest.iec104ControlInventory["rows"]=QJsonArray{row};
        auto wrongMetadata=metadata;wrongMetadata.context=context(wrong);
        QVERIFY(service.prepareBundle(wrongMetadata,wrong,welcome,&result,factory,caps,&error));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("rejected"));
        QVERIFY(service.activeIec104ControlInventory().isEmpty());
        QVERIFY(service.prepareBundle(metadata,*bundle,welcome,&result,factory,caps,&error));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("prepared"));
        QVERIFY(service.activeIec104ControlInventoryStatus().isEmpty());
        QByteArray activation;
        QSignalSpy results(&service,&Scada::ManagedConfigService::resultReady);
        auto stale=metadata.context;stale.configRevision="revision-other";
        QVERIFY(encodeActivation(stale,&activation));
        QVERIFY(service.activate(activation,welcome));
        QTRY_COMPARE(results.size(),1);
        QCOMPARE(QJsonDocument::fromJson(results.takeFirst().at(0).toByteArray()).object()["phase"].toString(),QString("rejected"));
        QVERIFY(service.activeIec104ControlInventoryStatus().isEmpty());
        QVERIFY(encodeActivation(metadata.context,&activation));
        QVERIFY(service.activate(activation,welcome));
        QTRY_COMPARE_WITH_TIMEOUT(results.size(),1,5000);
        QCOMPARE(QJsonDocument::fromJson(results.takeFirst().at(0).toByteArray()).object()["phase"].toString(),QString("applied"));
        QCOMPARE(service.activeIec104ControlInventory(),bundle->manifest.iec104ControlInventory);
        const auto status=service.activeIec104ControlInventoryStatus();
        QCOMPARE(status["rows"],QJsonValue(inventoryCount));QCOMPARE(status["executionEnabled"],QJsonValue(false));
        QCOMPARE(status["revisionId"],QJsonValue("revision-4"));
        QCOMPARE(status["inventorySha256"].toString().toLatin1(),runtimeBundleIec104ControlInventorySha256(bundle->manifest));
        const auto serverId=PowerComm::ForwardModel::runtimeForwardingChannelId(u"project-a",u"upstream");
        if(realListener){
            using PowerComm::Iec104::Iec104Client;
            Iec104Client master;master.setAutoReconnect(false);master.setAsduAddr(11);
            QSignalSpy receipts(&master,&Iec104Client::commandFinished);
            QSignalSpy telemetry(&master,&Iec104Client::yxDataReceived);
            master.connectTo("127.0.0.1",upstreamPort);
            QTRY_COMPARE(master.state(),Iec104Client::Connected);
            QTRY_COMPARE(service.runtime().channelManager()->state({"input"}),ChannelState::Running);
            device.setPointValue(1,1,true,0,0,true);
            QTRY_VERIFY(!telemetry.isEmpty());
            QCOMPARE(downstream.size(),0);
            const auto verifyDenied=[&](int type,int ioa,double value,bool select){
                const int before=receipts.size();
                QVERIFY(master.sendTypedCommand(ioa,type,value,select));
                QTRY_COMPARE(receipts.size(),before+1);
                QVERIFY(!receipts.last().at(2).toBool());
                QCOMPARE(downstream.size(),0);
            };
            verifyDenied(45,100,1,true);verifyDenied(45,100,1,false);
            verifyDenied(50,101,22.5,true);verifyDenied(50,101,22.5,false);
            master.disconnect();QVERIFY(service.runtime().stop());return;
        }
        QVERIFY(factory->endpoints.contains(serverId)); // Simulated telemetry listener, no protocol control setup.
        QVERIFY(service.runtime().project().forwardRules.size()==1);

        auto next=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source,u"revision-5",2,u"node-1",nullptr,&error);
        QVERIFY2(next,qPrintable(error));
        row["downstreamCa"]=1;row["downstreamMode"]="selectBeforeExecute";
        next->manifest.iec104ControlInventory={{"schemaVersion",1},{"rows",QJsonArray{row}}};
        auto candidate=metadata;candidate.expectedActualRevision="revision-4";
        candidate.context=context(*next);candidate.context.configRevision="revision-5";candidate.context.publicationId="publication-2";
        auto replacementWelcome=welcome;replacementWelcome.expectedConfigRevisions["project-a"]="revision-4";
        auto failing=std::make_shared<SimulatedFactory>();failing->initialStates[serverId]=ChannelState::Error;
        QVERIFY(service.prepareBundle(candidate,*next,replacementWelcome,&result,failing,caps,&error));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("prepared"));
        QCOMPARE(service.activeIec104ControlInventory(),bundle->manifest.iec104ControlInventory);
        QVERIFY(encodeActivation(candidate.context,&activation));
        QVERIFY(service.activate(activation,replacementWelcome));
        QVERIFY(service.activeIec104ControlInventory().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(results.size(),1,5000);
        QCOMPARE(QJsonDocument::fromJson(results.takeFirst().at(0).toByteArray()).object()["phase"].toString(),QString("failed"));
        QCOMPARE(service.activeIec104ControlInventory(),bundle->manifest.iec104ControlInventory);
        QVERIFY(service.runtime().stop());
        QTRY_VERIFY(service.activeIec104ControlInventoryStatus().isEmpty());
    }
    Scada::ManagedConfigService restored(5000,path);
    QSignalSpy restoration(&restored,&Scada::ManagedConfigService::restored);
    QVERIFY(restored.restore(u"node-1",factory));
    QTRY_COMPARE_WITH_TIMEOUT(restoration.size(),1,5000);
    QVERIFY(restoration.first().at(0).toBool());
    QCOMPARE(restored.activeIec104ControlInventory(),bundle->manifest.iec104ControlInventory);
    QVERIFY(restored.runtime().stop());
}

void RuntimeTests::managedTlsClientStagesBundleBeforeActivation()
{
    using namespace PowerComm::ForwardWire;
    using namespace powercommscada::integration::forward_;
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), "localhost"));
    QVERIFY(makeTestCertificate(directory.path(), "client"));
    RuntimeModelSource source; source.projectId = "project-a";
    RuntimeIec104ChannelSource channel;
    channel.channelId="input";channel.name="input";channel.nodeId="node-1";
    channel.protocolId="iec104";channel.enabled=true;channel.configured=true;channel.acquisitionRole=true;
    channel.remoteAddress="127.0.0.1";channel.port=2404;channel.commonAddress=1;channel.stationTimeZone="UTC";
    source.channels.append(channel);
    auto secondChannel = channel; secondChannel.channelId="input-2"; secondChannel.name="input-2";
    secondChannel.port=2405; source.channels.append(secondChannel);
    for (int i=0; i<501; ++i) {
        RuntimePointSource point; point.pointId=QString("point-%1").arg(i);point.name=point.pointId;
        point.type=RuntimePointType::SinglePoint;
        point.inputs.append({QString("binding-%1").arg(i),i%2?"input-2":"input",quint32(i+1),1,true});
        source.points.append(point);
    }
    QString error;
    auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source,u"revision-4",1,u"node-1",nullptr,&error);
    QVERIFY2(bundle,qPrintable(error)); QCOMPARE(bundle->blocks.size(),2);
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(directory.path(),"localhost","client"));
    QVERIFY(server.listen(QHostAddress::LocalHost,0));
    QPointer<QSslSocket> socket;
    QObject::connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]{socket=qobject_cast<QSslSocket *>(server.nextPendingConnection());});
    const auto path=directory.filePath("managed.json");
    Scada::ManagedConfigService service(5000,path);
    Scada::ManagedScadaTlsClient client;
    auto hello=handshakeHello(); hello.appliedConfigRevision.clear();
    hello.capabilities.unite({"capabilityNegotiationV1","runtimeBundleV1","partitionedPointStreamV1","pointSnapshotCompactV2"});
    QVERIFY(client.connectToScada("127.0.0.1",server.serverPort(),"localhost",
        testTlsConfiguration(directory.path(),"client","localhost"),hello,&service,std::make_shared<SimulatedFactory>()));
    QTRY_VERIFY_WITH_TIMEOUT(socket,5000); QByteArray buffer; QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
    auto welcome=QJsonDocument::fromJson(encodedWelcome()).object();
    welcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","partitionedPointStreamV1","pointSnapshotCompactV2","runtimeBundleV1"};
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QTRY_VERIFY_WITH_TIMEOUT(client.isReady(),5000);
    RuntimeBundleMessage begin;
    begin.identity={"project-a","node-1","instance-1","publication-1","revision-4",7,
        QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex()};
    begin.manifest=bundle->manifest;begin.initiatedBy="tester";
    begin.requiredCapabilities={"runtimeBundleV1","partitionedPointStreamV1","pointSnapshotCompactV2"};
    socket->write(tlsFrame(encodeRuntimeBundleMessage(begin)));
    auto ack=decodeRuntimeBundleMessage(takeTlsFrame(socket,&buffer));QVERIFY(ack);
    QCOMPARE(ack->blockIndex,qsizetype(-1));QCOMPARE(ack->ackSha256,begin.identity.manifestSha256);
    for(qsizetype i=0;i<bundle->blocks.size();++i){
        RuntimeBundleMessage block;block.kind=RuntimeBundleMessageKind::Block;block.identity=begin.identity;
        block.blockIndex=i;block.block=bundle->blocks[i];
        socket->write(tlsFrame(encodeRuntimeBundleMessage(block)));
    }
    const auto stagingDirectory=QDir(path+".bundles").filePath(QString::fromLatin1(
        QCryptographicHash::hash("publication-1",QCryptographicHash::Sha256).toHex()));
    for(qsizetype i=0;i<bundle->blocks.size();++i){
        ack=decodeRuntimeBundleMessage(takeTlsFrame(socket,&buffer));QVERIFY(ack);
        QCOMPARE(ack->blockIndex,i);QCOMPARE(ack->ackSha256,bundle->manifest.blocks[i].sha256);
        QFile persisted(QDir(stagingDirectory).filePath(QString("block-%1.json").arg(i)));
        QVERIFY(persisted.open(QIODevice::ReadOnly));QCOMPARE(persisted.readAll(),bundle->blocks[i]);
        QVERIFY(!QFile::exists(path));QVERIFY(service.actualRevision().isEmpty());
    }
    const auto prepared=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
    QCOMPARE(prepared["phase"],QJsonValue("prepared"));QVERIFY(!QFile::exists(path));
    ForwardConfigContext context{"project-a","node-1","instance-1",7,"publication-1","revision-4",begin.identity.manifestSha256};
    QByteArray activate;QVERIFY(ForwardConfigCodec::encodeActivate(context,&activate));
    socket->write(tlsFrame(activate));
    const auto applied=QJsonDocument::fromJson(takeTlsFrame(socket,&buffer)).object();
    QCOMPARE(applied["phase"],QJsonValue("applied"));QCOMPARE(service.actualRevision(),QString("revision-4"));
    QVERIFY(service.realtimeOnly());QVERIFY(QFile::exists(path));
    QCOMPARE(service.partitionPlan()->partitions.size(),2);
    client.disconnectFromScada();
    socket->deleteLater(); socket = nullptr; buffer.clear();
    for (const auto &binding : service.pointSource()->bindings()) {
        const auto event = streamEvent(binding,1,5,true);
        QVERIFY(service.runtime().pointStore()->update(event.current,event.propagation));
    }
    QTRY_COMPARE_WITH_TIMEOUT(service.pointSource()->latest().size(),501,5000);

    hello.appliedConfigRevision="revision-4"; hello.maxBatchBytes=65536;
    hello.capabilities.insert("configStateQuery");
    hello.supportedValueKinds.insert("singlePoint");
    welcome["maxBatchBytes"]=65536;
    welcome["projects"]=QJsonArray{QJsonObject{{"projectId","project-a"},{"expectedConfigRevision","revision-4"}}};
    {
        Scada::ManagedScadaTlsClient unsupported;
        QSignalSpy failed(&unsupported,&Scada::ManagedScadaTlsClient::pointStreamFailed);
        auto oldHello=hello;oldHello.capabilities.remove("runtimeBundleV1");oldHello.capabilities.remove("partitionedPointStreamV1");
        auto oldWelcome=welcome;oldWelcome["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1"};
        QVERIFY(unsupported.connectToScada("127.0.0.1",server.serverPort(),"localhost",
            testTlsConfiguration(directory.path(),"client","localhost"),oldHello,&service));
        QTRY_VERIFY_WITH_TIMEOUT(socket,5000); QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
        socket->write(tlsFrame(QJsonDocument(oldWelcome).toJson(QJsonDocument::Compact)));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(),1,5000);
        QCOMPARE(failed[0][0].toString(),QString("PARTITIONED_STREAM_CONTEXT"));
    }
    socket->deleteLater();socket=nullptr;buffer.clear();
    Scada::ManagedScadaTlsClient streamClient(nullptr,3000);
    QVERIFY(streamClient.connectToScada("127.0.0.1",server.serverPort(),"localhost",
        testTlsConfiguration(directory.path(),"client","localhost"),hello,&service));
    QTRY_VERIFY_WITH_TIMEOUT(socket,5000); QVERIFY(!takeTlsFrame(socket,&buffer).isEmpty());
    socket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QTRY_VERIFY_WITH_TIMEOUT(streamClient.isReady(),5000);
    const auto blocked=service.partitionPlan()->partitions[0].partitionId;
    const auto healthy=service.partitionPlan()->partitions[1].partitionId;
    bool blockedEnd=false, healthyBarrier=false, querySent=false, queryReceived=false;
    auto respond=[&](const PartitionDataFrame &frame,const QByteArray &encoded) {
        PartitionDataFrame ack; ack.identity=frame.identity; ack.sequence=frame.sequence;
        if(frame.kind==PartitionDataKind::SnapshotBegin||frame.kind==PartitionDataKind::SnapshotChunk||frame.kind==PartitionDataKind::SnapshotCursor) ack.kind=PartitionDataKind::SnapshotProgressAck;
        else if(frame.kind==PartitionDataKind::SnapshotEnd) ack.kind=PartitionDataKind::SnapshotAck;
        else if(frame.kind==PartitionDataKind::Delta) ack.kind=PartitionDataKind::DeltaAck;
        else {ack.kind=PartitionDataKind::SyncBarrierAck;ack.streamId=frame.streamId;ack.snapshotId=frame.snapshotId;}
        ack.receiptSha256=QCryptographicHash::hash(frame.kind==PartitionDataKind::SyncBarrier?encoded:frame.payload,
                                                  QCryptographicHash::Sha256).toHex();
        socket->write(tlsFrame(encodePartitionDataFrame(ack)));
    };
    for(int i=0;i<30&&(!healthyBarrier||!queryReceived);++i) {
        const auto bytes=takeTlsFrame(socket,&buffer); QVERIFY(!bytes.isEmpty());QVERIFY(bytes.size()+4<=65536);
        if(bytes.startsWith('{')) {
            const auto response=QJsonDocument::fromJson(bytes).object();
            QCOMPARE(response["messageType"].toString(),QString("ConfigState"));
            QCOMPARE(response["state"].toString(),QString("committed"));queryReceived=true;continue;
        }
        const auto frame=decodePartitionDataFrame(bytes);QVERIFY(frame);
        if(frame->kind==PartitionDataKind::SnapshotBegin&&!querySent) {
            const QJsonObject query{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","QueryConfigState"},
                {"requestId","partition-test-query"},{"projectId","project-a"},{"nodeId","node-1"},
                {"instanceId","instance-1"},{"sessionEpoch","7"}};
            socket->write(tlsFrame(QJsonDocument(query).toJson(QJsonDocument::Compact)));querySent=true;
        }
        if(frame->kind==PartitionDataKind::SnapshotBegin||frame->kind==PartitionDataKind::SnapshotChunk||frame->kind==PartitionDataKind::SnapshotCursor) {
            respond(*frame,bytes);
        } else if(frame->kind==PartitionDataKind::SnapshotEnd) {
            if(frame->identity.partitionId==blocked) blockedEnd=true;
            else respond(*frame,bytes);
        } else if(frame->kind==PartitionDataKind::SyncBarrier) {
            QCOMPARE(frame->identity.partitionId,healthy);respond(*frame,bytes);healthyBarrier=true;
        }
    }
    QVERIFY(blockedEnd);QVERIFY(healthyBarrier);QVERIFY(queryReceived);
    const auto pointId=service.partitionPlan()->partitions[1].points[0].pointId;
    const auto binding=service.pointSource()->bindings().value(pointId);
    const auto update=streamEvent(binding,1,5,false);
    QVERIFY(service.runtime().pointStore()->update(update.current,update.propagation));
    const auto dataBytes=takeTlsFrame(socket,&buffer);
    const auto data=decodePartitionDataFrame(dataBytes);QVERIFY(data);
    QCOMPARE(data->kind,PartitionDataKind::Delta);QCOMPARE(data->identity.partitionId,healthy);
    respond(*data,dataBytes);respond(*data,dataBytes); // duplicate memory ACK is idempotent
    const auto resyncBytes=takeTlsFrame(socket,&buffer);
    const auto resync=decodePartitionDataFrame(resyncBytes);QVERIFY(resync);
    QCOMPARE(resync->kind,PartitionDataKind::Resync);QCOMPARE(resync->identity.partitionId,blocked);
    QCOMPARE(streamClient.partitionTransportStats()["resynchronizations"].toString(),QString("1"));
    auto confirmation=*resync;confirmation.kind=PartitionDataKind::ResyncAck;++confirmation.identity.incarnation;
    socket->write(tlsFrame(encodePartitionDataFrame(confirmation)));
    const auto restarted=decodePartitionDataFrame(takeTlsFrame(socket,&buffer));QVERIFY(restarted);
    QCOMPARE(restarted->kind,PartitionDataKind::SnapshotBegin);QCOMPARE(restarted->identity.incarnation,quint64(2));
    QVERIFY(streamClient.isReady());
}

void RuntimeTests::managedTlsClientAppliesOnlyThroughAuthenticatedSession()
{
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("client")));

    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(
        directory.path(), QStringLiteral("localhost"), QStringLiteral("client")));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> serverSocket;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        serverSocket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });

    const QString snapshotPath = directory.filePath(QStringLiteral("applied.json"));
    Scada::ManagedConfigService service(1000, snapshotPath);
    Scada::ManagedScadaTlsClient client;
    auto declaration = handshakeHello();
    declaration.appliedConfigRevision.clear();
    QVERIFY(client.connectToScada(
        QStringLiteral("127.0.0.1"), server.serverPort(),
        QStringLiteral("localhost"),
        testTlsConfiguration(directory.path(), QStringLiteral("client"),
                             QStringLiteral("localhost")),
        declaration, &service, std::make_shared<SimulatedFactory>()));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray serverBuffer;
    const QByteArray helloFrame = takeTlsFrame(serverSocket, &serverBuffer);
    QVERIFY(!helloFrame.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(helloFrame).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ForwardHello")));
    serverSocket->write(tlsFrame(encodedWelcome()));
    QTRY_VERIFY_WITH_TIMEOUT(client.isReady(), 5000);
    QVERIFY(client.welcome());
    QCOMPARE(client.welcome()->sessionEpoch, quint64(7));

    const QByteArray prepare = preparePayload();
    serverSocket->write(tlsFrame(prepare));
    const QByteArray prepared = takeTlsFrame(serverSocket, &serverBuffer);
    QVERIFY(!prepared.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(prepared).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("prepared")));
    QVERIFY(!QFile::exists(snapshotPath));

    serverSocket->write(tlsFrame(activatePayload(prepare)));
    const QByteArray applied = takeTlsFrame(serverSocket, &serverBuffer);
    QVERIFY(!applied.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(applied).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("applied")));
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-4"));
    QVERIFY(QFile::exists(snapshotPath));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Running);

    serverSocket->abort();
    QTRY_VERIFY_WITH_TIMEOUT(!client.isReady(), 5000);
    QCOMPARE(service.actualRevision(), QStringLiteral("revision-4"));
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Running);
    QVERIFY(service.runtime().stop());
}

void RuntimeTests::managedTlsClientRejectsUntrustedWelcome()
{
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("client")));
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(
        directory.path(), QStringLiteral("localhost"), QStringLiteral("client")));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> serverSocket;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        serverSocket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    Scada::ManagedConfigService service;
    auto declaration = handshakeHello();
    declaration.appliedConfigRevision.clear();
    {
        Scada::ManagedScadaTlsClient client;
        QSignalSpy disconnected(&client, &Scada::ManagedScadaTlsClient::disconnected);
        QVERIFY(client.connectToScada(
            QStringLiteral("127.0.0.1"), server.serverPort(),
            QStringLiteral("wrong.example"),
            testTlsConfiguration(directory.path(), QStringLiteral("client"),
                                 QStringLiteral("localhost")),
            declaration, &service));
        QTRY_COMPARE_WITH_TIMEOUT(disconnected.size(), 1, 5000);
        QVERIFY(!client.isReady());
    }
    if (serverSocket) {
        serverSocket->abort();
        serverSocket->deleteLater();
        serverSocket = nullptr;
    }
    Scada::ManagedScadaTlsClient client;
    QSignalSpy disconnected(&client, &Scada::ManagedScadaTlsClient::disconnected);
    QVERIFY(client.connectToScada(
        QStringLiteral("127.0.0.1"), server.serverPort(),
        QStringLiteral("localhost"),
        testTlsConfiguration(directory.path(), QStringLiteral("client"),
                             QStringLiteral("localhost")),
        declaration, &service));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray serverBuffer;
    QVERIFY(!takeTlsFrame(serverSocket, &serverBuffer).isEmpty());
    QJsonObject invalid = QJsonDocument::fromJson(encodedWelcome()).object();
    invalid.insert(QStringLiteral("nodeId"), QStringLiteral("node-other"));
    serverSocket->write(tlsFrame(QJsonDocument(invalid).toJson(QJsonDocument::Compact)));
    QTRY_COMPARE_WITH_TIMEOUT(disconnected.size(), 1, 5000);
    QVERIFY(!client.isReady());
    QCOMPARE(service.runtime().state(), ProjectRuntimeState::Empty);
    QVERIFY(service.actualRevision().isEmpty());
}

void RuntimeTests::emptyManagedProcessIsReadyBeforeCenterBusinessSelection()
{
#ifndef Q_OS_LINUX
    QSKIP("Readiness datagram check requires Linux");
#else
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), "localhost"));
    QVERIFY(makeTestCertificate(directory.path(), "client"));
    const auto path=directory.filePath("notify.sock").toLocal8Bit();
    const int fd=::socket(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);QVERIFY(fd>=0);
    const auto closeSocket=qScopeGuard([fd]{::close(fd);});
    sockaddr_un address{};address.sun_family=AF_UNIX;QVERIFY(path.size()<sizeof(address.sun_path));
    std::memcpy(address.sun_path,path.constData(),size_t(path.size()));
    QVERIFY(::bind(fd,reinterpret_cast<sockaddr *>(&address),sizeof(address))==0);
    QTcpServer portProbe;QVERIFY(portProbe.listen(QHostAddress::LocalHost,0));
    const auto closedPort=portProbe.serverPort();portProbe.close();
    const auto snapshot=directory.filePath("applied.json");
    QStringList args{"--managed-snapshot",snapshot,"--managed-node-id","node-1",
        "--managed-authority-id","scada-test","--managed-machine-id","machine-1",
        "--scada-host","127.0.0.1","--scada-port",QString::number(closedPort),
        "--scada-peer-name","localhost","--scada-client-cert",directory.filePath("client.crt"),
        "--scada-client-key",directory.filePath("client.key"),"--scada-ca",directory.filePath("localhost.crt")};
    auto environment=QProcessEnvironment::systemEnvironment();environment.insert("NOTIFY_SOCKET",QString::fromLocal8Bit(path));
    QProcess denied;denied.setProcessEnvironment(environment);denied.start(FORWARDER_EXECUTABLE,args);
    QVERIFY(denied.waitForFinished(5000));QCOMPARE(denied.exitCode(),2);
    QByteArray message(8192,Qt::Uninitialized);QVERIFY(::recv(fd,message.data(),size_t(message.size()),MSG_DONTWAIT)<0);
    QProcess process;process.setProcessEnvironment(environment);
    args.append("--allow-first-activation");process.start(FORWARDER_EXECUTABLE,args);
    QVERIFY(process.waitForStarted(5000));qint64 length=-1;
    QTRY_VERIFY_WITH_TIMEOUT(length>0||(length=::recv(fd,message.data(),size_t(message.size()),MSG_DONTWAIT))>0,5000);
    message.resize(length);QVERIFY(message.split('\n').contains("READY=1"));
    QCOMPARE(process.state(),QProcess::Running);QVERIFY(!QFile::exists(snapshot));
    process.terminate();QVERIFY(process.waitForFinished(5000));QCOMPARE(process.exitCode(),0);
#endif
}

void RuntimeTests::managedProcessFirstActivationThroughTls()
{
#ifndef Q_OS_UNIX
    QSKIP("Process termination check requires Unix signals");
#else
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("localhost")));
    QVERIFY(makeTestCertificate(directory.path(), QStringLiteral("client")));
    QSslServer server;
    server.setSslConfiguration(testTlsConfiguration(
        directory.path(), QStringLiteral("localhost"), QStringLiteral("client")));
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QPointer<QSslSocket> serverSocket;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        serverSocket = qobject_cast<QSslSocket *>(server.nextPendingConnection());
    });
    QTcpServer portProbe;
    QVERIFY(portProbe.listen(QHostAddress::LocalHost, 0));
    const quint16 channelPort = portProbe.serverPort();
    portProbe.close();
    auto model = project();
    model.channels[0].role = ChannelRole::Server;
    Iec104ServerConfig channel;
    channel.listenAddress = QStringLiteral("127.0.0.1");
    channel.port = channelPort;
    model.channels[0].config = channel;
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);

    const QString snapshotPath = directory.filePath(QStringLiteral("applied.json"));
    const QStringList managedArguments{
        QStringLiteral("--managed-snapshot"), snapshotPath,
        QStringLiteral("--managed-node-id"), QStringLiteral("node-1"),
        QStringLiteral("--managed-authority-id"), QStringLiteral("scada-test"),
        QStringLiteral("--managed-machine-id"), QStringLiteral("machine-1"),
        QStringLiteral("--scada-host"), QStringLiteral("127.0.0.1"),
        QStringLiteral("--scada-port"), QString::number(server.serverPort()),
        QStringLiteral("--scada-peer-name"), QStringLiteral("localhost"),
        QStringLiteral("--scada-client-cert"), directory.filePath(QStringLiteral("client.crt")),
        QStringLiteral("--scada-client-key"), directory.filePath(QStringLiteral("client.key")),
        QStringLiteral("--scada-ca"), directory.filePath(QStringLiteral("localhost.crt"))};
    QProcess denied;
    denied.start(QStringLiteral(FORWARDER_EXECUTABLE), managedArguments);
    QVERIFY(denied.waitForFinished(5000));
    QCOMPARE(denied.exitCode(), 2);
    QVERIFY(!QFile::exists(snapshotPath));
    QProcess process;
    QStringList allowedArguments = managedArguments;
    allowedArguments.append(QStringLiteral("--allow-first-activation"));
    allowedArguments.append({QStringLiteral("--observation-max-records"),QStringLiteral("2097152"),
                             QStringLiteral("--observation-max-bytes"),QStringLiteral("2147483648")});
    QProcess beforeActivation;
    beforeActivation.start(QStringLiteral(FORWARDER_EXECUTABLE), allowedArguments);
    QVERIFY(beforeActivation.waitForStarted(5000));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray preliminaryBuffer;
    const QByteArray preliminaryHello = takeTlsFrame(serverSocket, &preliminaryBuffer);
    QVERIFY(!preliminaryHello.isEmpty());
    QJsonObject preliminaryWelcome = QJsonDocument::fromJson(encodedWelcome()).object();
    preliminaryWelcome.insert(QStringLiteral("instanceId"),
        QJsonDocument::fromJson(preliminaryHello).object()
            .value(QStringLiteral("instanceId")));
    serverSocket->write(tlsFrame(QJsonDocument(preliminaryWelcome)
                                     .toJson(QJsonDocument::Compact)));
    beforeActivation.terminate();
    QVERIFY(beforeActivation.waitForFinished(5000));
    QCOMPARE(beforeActivation.exitStatus(), QProcess::NormalExit);
    QCOMPARE(beforeActivation.exitCode(), 0);
    const auto budgetOutput=beforeActivation.readAllStandardError();
    QVERIFY2(budgetOutput.contains("Observation retention budget records=2097152"),budgetOutput.constData());
    QVERIFY(budgetOutput.contains("encodedBytes=2147483648"));
    serverSocket->deleteLater();
    serverSocket = nullptr;

    process.start(QStringLiteral(FORWARDER_EXECUTABLE), allowedArguments);
    QVERIFY(process.waitForStarted(5000));
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray buffer;
    const QByteArray hello = takeTlsFrame(serverSocket, &buffer);
    QVERIFY2(!hello.isEmpty(), process.readAllStandardError().constData());
    const QJsonObject helloObject = QJsonDocument::fromJson(hello).object();
    QCOMPARE(helloObject.value(QStringLiteral("messageType")), QJsonValue(QStringLiteral("ForwardHello")));
    QCOMPARE(helloObject.value(QStringLiteral("appliedConfigRevision")), QJsonValue(QJsonValue::Null));
    const QString instanceId = helloObject.value(QStringLiteral("instanceId")).toString();
    QVERIFY(!instanceId.isEmpty());

    QJsonObject welcome = QJsonDocument::fromJson(encodedWelcome()).object();
    welcome.insert(QStringLiteral("instanceId"), instanceId);
    serverSocket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QJsonObject prepare = QJsonDocument::fromJson(preparePayload(encoded.value())).object();
    prepare.insert(QStringLiteral("instanceId"), instanceId);
    const QByteArray prepareBytes = QJsonDocument(prepare).toJson(QJsonDocument::Compact);
    serverSocket->write(tlsFrame(prepareBytes));
    const QByteArray prepared = takeTlsFrame(serverSocket, &buffer);
    QVERIFY2(!prepared.isEmpty(), process.readAllStandardError().constData());
    QCOMPARE(QJsonDocument::fromJson(prepared).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("prepared")));
    QVERIFY(!QFile::exists(snapshotPath));
    serverSocket->write(tlsFrame(activatePayload(prepareBytes)));
    const QByteArray applied = takeTlsFrame(serverSocket, &buffer);
    QVERIFY2(!applied.isEmpty(), process.readAllStandardError().constData());
    QCOMPARE(QJsonDocument::fromJson(applied).object().value(QStringLiteral("phase")),
             QJsonValue(QStringLiteral("applied")));
    QVERIFY(QFile::exists(snapshotPath));
    serverSocket->abort();
    serverSocket->deleteLater();
    serverSocket = nullptr;
    QCOMPARE(process.state(), QProcess::Running);
    QTRY_VERIFY_WITH_TIMEOUT(serverSocket, 5000);
    QByteArray reconnectedBuffer;
    const QByteArray reconnectedHello = takeTlsFrame(serverSocket, &reconnectedBuffer);
    QVERIFY2(!reconnectedHello.isEmpty(), process.readAllStandardError().constData());
    const QJsonObject reconnectedObject = QJsonDocument::fromJson(reconnectedHello).object();
    QCOMPARE(reconnectedObject.value(QStringLiteral("appliedConfigRevision")),
             QJsonValue(QStringLiteral("revision-4")));
    QVERIFY(reconnectedObject.value(QStringLiteral("instanceId")) != QJsonValue(instanceId));
    welcome.insert(QStringLiteral("instanceId"),
                   reconnectedObject.value(QStringLiteral("instanceId")));
    welcome.insert(QStringLiteral("projects"), QJsonArray{
        QJsonObject{{QStringLiteral("projectId"), QStringLiteral("project-a")},
                    {QStringLiteral("expectedConfigRevision"),
                     QStringLiteral("revision-4")}}});
    serverSocket->write(tlsFrame(QJsonDocument(welcome).toJson(QJsonDocument::Compact)));
    QJsonObject replacement = prepare;
    replacement.insert(QStringLiteral("instanceId"),
                       reconnectedObject.value(QStringLiteral("instanceId")));
    replacement.insert(QStringLiteral("expectedActualRevision"),
                       QStringLiteral("revision-4"));
    replacement.insert(QStringLiteral("configRevision"), QStringLiteral("revision-5"));
    serverSocket->write(tlsFrame(QJsonDocument(replacement).toJson(QJsonDocument::Compact)));
    const QByteArray deniedReplacement = takeTlsFrame(serverSocket, &reconnectedBuffer);
    QVERIFY2(!deniedReplacement.isEmpty(), process.readAllStandardError().constData());
    const QJsonObject deniedResult = QJsonDocument::fromJson(deniedReplacement).object();
    QCOMPARE(deniedResult.value(QStringLiteral("phase")), QJsonValue(QStringLiteral("prepared")));
    const auto replacementBytes = QJsonDocument(replacement).toJson(QJsonDocument::Compact);
    serverSocket->write(tlsFrame(activatePayload(replacementBytes)));
    const auto replacementResult = takeTlsFrame(serverSocket, &reconnectedBuffer);
    QCOMPARE(QJsonDocument::fromJson(replacementResult).object().value("phase"), QJsonValue("applied"));
    process.terminate();
    QVERIFY(process.waitForFinished(5000));
    QCOMPARE(process.exitCode(), 0);
    const auto observationFiles=QDir(directory.path()).entryList({"observations-authority-*.db"},QDir::Files);
    QCOMPARE(observationFiles.size(),1);const auto observationPath=directory.filePath(observationFiles[0]);
    QVERIFY(QFile::rename(observationPath,observationPath+".preserved"));
    QVERIFY(QDir().mkdir(observationPath)); // an unusable queue cannot silently bypass an explicit budget
    QProcess unavailable;unavailable.start(QStringLiteral(FORWARDER_EXECUTABLE),allowedArguments);
    QVERIFY(unavailable.waitForFinished(5000));QCOMPARE(unavailable.exitCode(),3);
    QVERIFY(unavailable.readAllStandardError().contains("Explicit observation retention queue unavailable"));
    QVERIFY(QFile::exists(observationPath+".preserved"));
#endif
}

QTEST_MAIN(RuntimeTests)
#include "runtime_tests.moc"
