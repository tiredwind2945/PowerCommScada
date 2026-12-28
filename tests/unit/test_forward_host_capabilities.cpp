#include "managedscadatlsclient.h"
#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include "managedconfigsnapshot.h"
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/iec104/iec104server.h>
#include <QTcpServer>
#include <QSignalSpy>
#include <QSemaphore>
#include <QRecursiveMutex>
#include <powercomm/forwardwire/RecoveryObservation.h>
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/RecoveryObservationComposition.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <thread>
#include <stdexcept>
#include <vector>

using namespace powercommscada;
namespace fw = integration::forward_;

namespace {
bool certificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes",
        "-days", "1", "-keyout", name + ".key", "-out", name + ".crt",
        "-subj", "/CN=" + name, "-addext", "subjectAltName=DNS:localhost"});
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate cert(const QString &directory, const QString &name)
{
    const auto certificates = QSslCertificate::fromPath(directory + "/" + name + ".crt");
    return certificates.isEmpty() ? QSslCertificate{} : certificates.first();
}

QSslConfiguration configuration(const QString &directory, const QString &name,
    const QList<QSslCertificate> &trusted)
{
    auto result = QSslConfiguration::defaultConfiguration();
    result.setProtocol(QSsl::TlsV1_3OrLater);
    result.setLocalCertificate(cert(directory, name));
    QFile file(directory + "/" + name + ".key");
    if (file.open(QIODevice::ReadOnly)) result.setPrivateKey(QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem));
    result.setCaCertificates(trusted);
    result.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return result;
}

QByteArray bytes(const QJsonObject &object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }

QByteArray frame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()), reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray takeFrame(QSslSocket *socket, QByteArray *buffer)
{
    for (int attempt = 0; attempt < 500; ++attempt) {
        *buffer += socket->readAll();
        if (buffer->size() >= 4) {
            const quint32 size = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer->constData()));
            if (buffer->size() >= qsizetype(size) + 4) {
                const auto payload = buffer->mid(4, size);
                buffer->remove(0, size + 4);
                return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}

QByteArray hello(bool declaresAnchor = true, bool compact = false)
{
    QJsonArray capabilities{"pointSnapshotCursor", "pointUpdateBatch", "eventBatch",
        "capabilityNegotiationV1", "controlSimulationV1", "iec61850DataV1", "iec61850ResourcesV1"};
    if (declaresAnchor) capabilities.append("alarmRecoveryAnchorV1");
    if (compact) capabilities.append("pointSnapshotCompactV2");
    return bytes({{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "ForwardHello"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"},
        {"machineIdentityId", "machine-1"}, {"mode", "managed"},
        {"appliedConfigRevision", "revision-3"}, {"capabilities", capabilities},
        {"maxBatchBytes", 4096}, {"supportedValueKinds", QJsonArray{"doublePoint"}},
        {"sourceProtocols", QJsonArray{"iec104"}}});
}

app::AppConfig::ForwardIngressSettings settings(const QString &directory)
{
    app::AppConfig::ForwardIngressSettings result;
    result.enabled = true;
    result.port = 0;
    result.serverCertificatePath = directory + "/localhost.crt";
    result.serverPrivateKeyPath = directory + "/localhost.key";
    result.caCertificatePath = directory + "/client.crt";
    app::AppConfig::ForwardIngressSettings::Registration registration;
    registration.certificateSha256 = QCryptographicHash::hash(
        cert(directory, "client").toDer(), QCryptographicHash::Sha256).toHex();
    registration.nodeId = "node-1";
    registration.machineIdentityId = "machine-1";
    registration.projectIds = {QStringLiteral("project-a")};
    result.registrations = {registration};
    return result;
}

app::ForwardIngress::PublishedBindingsLoader bindingsLoader()
{
    return [](QStringView, QStringView, QStringView, QString *)
        -> std::optional<QHash<QString, fw::TrustedSnapshotBinding>> {
        return QHash<QString, fw::TrustedSnapshotBinding>{
            {"point-1", {"binding-1", "channel-1", "iec104", "doublePoint"}}};
    };
}

struct SnapshotFrames {
    QList<QByteArray> payloads;
    QByteArray digest;
};

SnapshotFrames snapshotFrames(bool compact = false)
{
    const auto envelope = [compact](QString type) {
        return QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", compact?2:1}, {"messageType", type},
            {"projectId", "project-a"}, {"nodeId", "node-1"}, {"instanceId", "instance-1"},
            {"configRevision", "revision-3"}, {"streamId", "point-stream-1"},
            {"snapshotId", "snapshot-1"}};
    };
    auto begin = envelope("BeginPointSnapshot");
    begin.insert("pointCount", 1);
    begin.insert("chunkCount", 1);
    begin.insert("nextSequence", "5");
    auto chunk = envelope("PointSnapshotChunk");
    chunk.insert("chunkIndex", 0);
    chunk.insert("points", QJsonArray{QJsonObject{{"pointId", "point-1"},
        {"bindingId", "binding-1"}, {"channelId", "channel-1"}, {"sourceGeneration", "1"},
        {"value", QJsonObject{{"kind", "doublePoint"}, {"value", "on"}}},
        {"quality", QJsonObject{{"validity", "good"}, {"freshness", "fresh"},
            {"test", false}, {"substituted", false}, {"raw", QJsonValue::Null}}},
        {"sourceTime", QJsonValue::Null},
        {"receivedTime", QJsonObject{{"seconds", "101"}, {"nanos", 0}}}}});
    const auto chunkBytes = bytes(chunk);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char length[8];
    qToBigEndian<quint64>(quint64(chunkBytes.size()), reinterpret_cast<uchar *>(length));
    hash.addData(QByteArrayView(length, 8));
    hash.addData(QByteArrayView(chunkBytes));
    const auto digest = hash.result();
    auto cursor = envelope("PointSnapshotCursor");
    cursor.insert("nextSequence", "5");
    cursor.insert("sourceGenerations", compact?QJsonArray{}:QJsonArray{QJsonObject{
        {"bindingId", "binding-1"}, {"generation", "1"}}});
    auto end = envelope("EndPointSnapshot");
    end.insert("pointCount", 1);
    end.insert("chunkCount", 1);
    end.insert("nextSequence", "5");
    end.insert("chunksSha256", QString::fromLatin1(digest.toHex()));
    return {{bytes(begin), chunkBytes, bytes(cursor), bytes(end)}, digest};
}

fw::AlarmRecoveryAnchor anchor(quint64 epoch, const QByteArray &digest)
{
    fw::AlarmRecoveryAnchor result;
    result.anchorId = "anchor-1";
    result.identity = {"project-a", "node-1", "instance-1", "revision-3", "point-stream-1"};
    result.sessionEpoch = epoch;
    result.snapshotId = "snapshot-1";
    result.pointNextSequence = 5;
    result.chunksSha256 = digest;
    result.eventStreamId = "event-stream-1";
    result.eventReplayFrom = 1;
    result.eventNextSequence = 1;
    result.captureId = "capture-1";
    return result;
}
struct CommittedRouteFixture {
    project::CurrentPublicationSource source;
    std::atomic_bool stampValid{true}, throwFactory{false}, block{false}, entered{false};
    QSemaphore release;
};
struct PartitionAuthorityFixture {
    QRecursiveMutex mutex;
    quint64 generation=1;
    bool open=true;
    void invalidate() {QMutexLocker lock(&mutex);++generation;open=false;}
    void renew() {QMutexLocker lock(&mutex);++generation;open=true;}
};
app::ForwardIngress::PartitionAuthorityGuardFactory partitionAuthority(
    const std::shared_ptr<PartitionAuthorityFixture> &state)
{
    return [state](QStringView project,QStringView node,QStringView revision)->transport::OutboundGuard {
        if(project!=u"project-a"||node!=u"node-1"||revision!=u"revision-3")return {};
        QMutexLocker lock(&state->mutex);if(!state->open)return {};
        const auto generation=state->generation;
        return [state,generation](const std::function<void()> &enqueue) {
            QMutexLocker lock(&state->mutex);
            if(!state->open||state->generation!=generation)return false;
            enqueue();return true;
        };
    };
}
struct NodeTrustFixture {
    std::atomic_bool entered{false};
    QSemaphore release;
    identity::ForwardNodeCredential credential;
};
class NodeTrustRepository final : public identity::IForwardNodeTrustRepository {
public:
    explicit NodeTrustRepository(std::shared_ptr<NodeTrustFixture> fixture) : m_fixture(std::move(fixture)) {}
    persistence::DbResult<std::optional<identity::ForwardNodeCredential>> find(QStringView) override {
        m_fixture->entered=true;
        if(!m_fixture->release.tryAcquire(1,5000))
            return persistence::DbResult<std::optional<identity::ForwardNodeCredential>>::failure({});
        return persistence::DbResult<std::optional<identity::ForwardNodeCredential>>::success(m_fixture->credential);
    }
    persistence::DbResult<identity::ForwardNodeCredential> replace(const identity::ForwardNodeMutation &) override {
        return persistence::DbResult<identity::ForwardNodeCredential>::failure({});
    }
private:
    std::shared_ptr<NodeTrustFixture> m_fixture;
};
class CommittedRouteRepository final : public project::IPublicationTaskRepository {
public:
    explicit CommittedRouteRepository(std::shared_ptr<CommittedRouteFixture> state):s(std::move(state)){}
    persistence::DbResult<project::PublicationRecoverySummary> reconcileInterrupted() override
    {return persistence::DbResult<project::PublicationRecoverySummary>::failure({});}
    persistence::DbResult<QHash<QString,QString>> activeRevisions(const QSet<QString>&) override
    {return persistence::DbResult<QHash<QString,QString>>::failure({});}
    persistence::DbResult<project::PublicationTask> createPending(QStringView,const project::NodeRuntimeArtifact&,QStringView,QStringView,bool) override
    {return persistence::DbResult<project::PublicationTask>::failure({});}
    persistence::DbResult<project::PublicationTask> createPendingFromStored(const project::PublicationTaskCreationRequest&,QStringView) override
    {return persistence::DbResult<project::PublicationTask>::failure({});}
    persistence::DbResult<std::optional<project::PublicationTask>> find(QStringView) override
    {return persistence::DbResult<std::optional<project::PublicationTask>>::failure({});}
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSource(QStringView,project::PublicationTaskStatus) override
    {return persistence::DbResult<project::CurrentPublicationSource>::failure({});}
    persistence::DbResult<project::CurrentPublicationSource> loadCommittedBundleBounded(QStringView id,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override {
        if(s->block){s->entered=true;if(!s->release.tryAcquire(1,5000))
            return persistence::DbResult<project::CurrentPublicationSource>::failure({});}
        if(id!=s->source.task.publicationId)return persistence::DbResult<project::CurrentPublicationSource>::failure({});
        auto result=s->source;
        result.runtimeBundle->publicationLease=budget.tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
        if(!result.runtimeBundle->publicationLease)return persistence::DbResult<project::CurrentPublicationSource>::failure({});
        return persistence::DbResult<project::CurrentPublicationSource>::success(std::move(result));
    }
    persistence::DbResult<void> verifyCommittedBundleStamp(const project::PublicationCommittedBundleStamp &stamp) override {
        const auto &task=s->source.task;
        if(!s->stampValid||stamp.publicationId!=task.publicationId||stamp.taskRowVersion!=task.rowVersion
            ||stamp.projectRowVersion!=s->source.projectRowVersion||stamp.revisionRowVersion!=s->source.revisionRowVersion
            ||stamp.manifestSha256!=task.modelSha256||stamp.planSha256!=s->source.runtimeBundle->bundle.manifest.planSha256)
            return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,{},"STAMP_CHANGED",false});
        return persistence::DbResult<void>::success();
    }
    persistence::DbResult<project::PublicationTask> expire(QStringView,quint64) override
    {return persistence::DbResult<project::PublicationTask>::failure({});}
    persistence::DbResult<project::PublicationTask> transition(QStringView,project::PublicationTaskStatus,project::PublicationTaskStatus,quint64) override
    {return persistence::DbResult<project::PublicationTask>::failure({});}
    persistence::DbResult<project::PublicationTask> commitAppliedSingleNode(QStringView,quint64,quint64,QStringView) override
    {return persistence::DbResult<project::PublicationTask>::failure({});}
private:
    std::shared_ptr<CommittedRouteFixture> s;
};
} // namespace

class TestForwardHostCapabilities final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void ingressCompactSnapshotWorksWithoutPartitionRuntime_data();
    void ingressCompactSnapshotWorksWithoutPartitionRuntime();
    void legacyIngressBoundsPublishedBindingsAcrossProjects();
    void legacyIngressBoundsCommittedBindingRefresh();
    void legacyIngressRetriesTransientBindingRefresh_data();
    void legacyIngressRetriesTransientBindingRefresh();
    void legacyIngressCancelsStaleBindingRetry();
    void rawTransportWindowsAndGroupCommit_data();
    void rawTransportWindowsAndGroupCommit();
    void rawTransportGlobalBudgetCountsInFlightWork_data();
    void rawTransportGlobalBudgetCountsInFlightWork();
    void disabledRawWriterCannotAdvertisePersistence();
    void actualForwardChannelStateFlowsThroughAuthenticatedIngress();
    void channelObservationsAreNegotiatedScopedAndInvalidated_data();
    void channelObservationsAreNegotiatedScopedAndInvalidated();
    void tlsSessionUsesExplicitHostCapabilities_data();
    void tlsSessionUsesExplicitHostCapabilities();
    void ingressOnlyNegotiatesAnchorsWithAnInstalledPersister_data();
    void ingressOnlyNegotiatesAnchorsWithAnInstalledPersister();
    void recoveryDisplayUpdatesNeverEnterBusinessConsumers_data();
    void recoveryDisplayUpdatesNeverEnterBusinessConsumers();
    void ingressCoverageConsumerOwnsPrecommitAdmission_data();
    void ingressCoverageConsumerOwnsPrecommitAdmission();
    void ingressRejectsUnnegotiatedAnchorBeforeCallingPersister();
    void ingressPreservesLocalCloseReasons();
    void ingressReplacementKeepsNewConnectionEvidence();
    void ingressSupportCanOnlyChangeWhileStopped();
    void ingressRejectsCrossThreadSupportChanges();
    void isolatedPartitionTlsAppliesAndResynchronizesIndependently();
    void isolatedNodeTrustRejectsRevocationDuringBackgroundRead();
    void isolatedCommittedBundleAssemblyFencesAndRetries();
    void isolatedCommittedStartupBypassesLegacyLimit();
    void partitionSessionRequiresCommittedRevision();
private:
    QTemporaryDir m_directory;
};

void TestForwardHostCapabilities::legacyIngressBoundsPublishedBindingsAcrossProjects()
{
    auto config = settings(m_directory.path());
    config.registrations[0].projectIds = {QStringLiteral("project-a"), QStringLiteral("project-b")};
    const auto active = QHash<QString, QString>{{"project-a", "revision-3"},
                                                {"project-b", "revision-3"}};
    const auto loader = [](int secondCount) {
        return [secondCount](QStringView project, QStringView, QStringView, QString *)
            -> std::optional<QHash<QString, fw::TrustedSnapshotBinding>> {
            QHash<QString, fw::TrustedSnapshotBinding> bindings;
            const int count = project == u"project-a" ? 100000 : secondCount;
            bindings.reserve(count);
            for (int i = 0; i < count; ++i)
                bindings.insert(QStringLiteral("point-%1").arg(i),
                                {QStringLiteral("binding-%1").arg(i), "channel-1", "iec104", "doublePoint"});
            return bindings;
        };
    };
    QString error;
    app::ForwardIngress accepted;
    QVERIFY2(accepted.start(config, active, &error, loader(100000)), qPrintable(error));
    accepted.stop();
    app::ForwardIngress rejected;
    QVERIFY(!rejected.start(config, active, &error, loader(100001)));
    QCOMPARE(error, QStringLiteral("节点已发布点位超过接收容量"));
}

void TestForwardHostCapabilities::legacyIngressBoundsCommittedBindingRefresh()
{
    auto config = settings(m_directory.path());
    config.registrations[0].projectIds = {QStringLiteral("project-a"), QStringLiteral("project-b")};
    const auto loader = [](QStringView, QStringView, QStringView revision, QString *)
        -> std::optional<QHash<QString, fw::TrustedSnapshotBinding>> {
        const int count = revision == u"revision-5" ? 100001 : 100000;
        QHash<QString, fw::TrustedSnapshotBinding> bindings;
        bindings.reserve(count);
        for (int i = 0; i < count; ++i)
            bindings.insert(QStringLiteral("point-%1").arg(i),
                            {QStringLiteral("binding-%1").arg(i), "channel-1", "iec104", "doublePoint"});
        return bindings;
    };
    app::ForwardIngress ingress;
    QString error;
    QVERIFY2(ingress.start(config, {{"project-a", "revision-3"}, {"project-b", "revision-3"}},
                           &error, loader), qPrintable(error));
    QSignalSpy installed(&ingress, &app::ForwardIngress::committedBindingsInstalled);
    project::PublicationTask task;
    task.publicationId = "publication-1"; task.projectId = "project-a";
    task.revisionId = "revision-4"; task.nodeId = "node-1"; task.initiatedBy = "tester";
    task.sourceRowVersion = 1; task.artifactRowVersion = 1; task.modelSha256 = QByteArray(64, 'a');
    task.status = project::PublicationTaskStatus::Completed;
    task.createdAtUtc = task.updatedAtUtc = QDateTime::currentDateTimeUtc();
    QVERIFY(ingress.adoptCommittedSingleNode(task));
    QTRY_COMPARE_WITH_TIMEOUT(installed.size(), 1, 30000);
    QCOMPARE(installed.takeFirst().at(2).toBool(), true);
    task.revisionId = "revision-5";
    QVERIFY(ingress.adoptCommittedSingleNode(task));
    QTRY_COMPARE_WITH_TIMEOUT(installed.size(), 1, 30000);
    QCOMPARE(installed.takeFirst().at(2).toBool(), false);
    ingress.stop();
}

void TestForwardHostCapabilities::legacyIngressRetriesTransientBindingRefresh_data()
{
    QTest::addColumn<bool>("failPolicies");
    QTest::newRow("binding-load")<<false;
    QTest::newRow("history-policy-load")<<true;
}

void TestForwardHostCapabilities::legacyIngressRetriesTransientBindingRefresh()
{
    QFETCH(bool,failPolicies);
    auto config=settings(m_directory.path());
    auto calls=std::make_shared<std::atomic<int>>(0);
    auto policyCalls=std::make_shared<std::atomic<int>>(0);
    auto permit=std::make_shared<QSemaphore>();
    const auto loader=[calls,permit,failPolicies](QStringView,QStringView,QStringView revision,QString *error)
        -> std::optional<QHash<QString,fw::TrustedSnapshotBinding>> {
        if(revision==u"revision-4"){
            const int n=++*calls;
            if(n==1 && !failPolicies){if(error)*error="temporary read failure";return std::nullopt;}
            if(n==2 && !failPolicies && !permit->tryAcquire(1,10000))return std::nullopt;
        }
        return QHash<QString,fw::TrustedSnapshotBinding>{{"point-1",{"binding-1","channel-1","iec104","singlePoint"}}};
    };
    const auto policies=[policyCalls,permit,failPolicies](QStringView,QStringView,QStringView revision,QString *error)
        -> std::optional<QHash<QString,history::HistoryRecordPolicy>> {
        if(revision==u"revision-4"){
            const int n=++*policyCalls;
            if(n==1 && failPolicies){if(error)*error="temporary policy failure";return std::nullopt;}
            if(n==2 && failPolicies && !permit->tryAcquire(1,10000))return std::nullopt;
        }
        return QHash<QString,history::HistoryRecordPolicy>{};
    };
    app::ForwardIngress ingress;QString error;
    QVERIFY2(ingress.start(config,{{"project-a","revision-3"}},&error,loader,{},nullptr,policies),qPrintable(error));
    QSignalSpy installed(&ingress,&app::ForwardIngress::committedBindingsInstalled);
    project::PublicationTask task;task.publicationId="publication-1";task.projectId="project-a";
    task.revisionId="revision-4";task.nodeId="node-1";task.initiatedBy="tester";
    task.sourceRowVersion=1;task.artifactRowVersion=1;task.modelSha256=QByteArray(64,'a');
    task.status=project::PublicationTaskStatus::Completed;
    task.createdAtUtc=task.updatedAtUtc=QDateTime::currentDateTimeUtc();
    QVERIFY(ingress.adoptCommittedSingleNode(task));
    QTRY_COMPARE_WITH_TIMEOUT(installed.size(),1,5000);
    QCOMPARE(installed.at(0).at(2).toBool(),false);
    if(failPolicies)QTRY_COMPARE_WITH_TIMEOUT(policyCalls->load(),2,5000);
    else QTRY_COMPARE_WITH_TIMEOUT(calls->load(),2,5000);
    QSslSocket blocked;blocked.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    blocked.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");
    QTRY_VERIFY_WITH_TIMEOUT(blocked.isEncrypted(),5000);
    auto greeting=QJsonDocument::fromJson(hello(false)).object();greeting["appliedConfigRevision"]="revision-4";
    blocked.write(frame(bytes(greeting)));
    QTRY_COMPARE_WITH_TIMEOUT(blocked.state(),QAbstractSocket::UnconnectedState,5000);
    QVERIFY(!ingress.activeSession(u"node-1"));
    permit->release();
    QTRY_COMPARE_WITH_TIMEOUT(installed.size(),2,10000);
    QCOMPARE(installed.at(1).at(2).toBool(),true);
    QCOMPARE(calls->load(),2);
    ingress.stop();
}

void TestForwardHostCapabilities::legacyIngressCancelsStaleBindingRetry()
{
    auto config=settings(m_directory.path());auto oldCalls=std::make_shared<std::atomic<int>>(0);
    const auto loader=[oldCalls](QStringView,QStringView,QStringView revision,QString *)
        -> std::optional<QHash<QString,fw::TrustedSnapshotBinding>> {
        if(revision==u"revision-4"){++*oldCalls;return std::nullopt;}
        return QHash<QString,fw::TrustedSnapshotBinding>{{"point-1",{"binding-1","channel-1","iec104","singlePoint"}}};
    };
    app::ForwardIngress ingress;QString error;
    QVERIFY2(ingress.start(config,{{"project-a","revision-3"}},&error,loader),qPrintable(error));
    QSignalSpy installed(&ingress,&app::ForwardIngress::committedBindingsInstalled);
    project::PublicationTask task;task.publicationId="publication-1";task.projectId="project-a";
    task.revisionId="revision-4";task.nodeId="node-1";task.initiatedBy="tester";
    task.sourceRowVersion=1;task.artifactRowVersion=1;task.modelSha256=QByteArray(64,'a');
    task.status=project::PublicationTaskStatus::Completed;task.createdAtUtc=task.updatedAtUtc=QDateTime::currentDateTimeUtc();
    QVERIFY(ingress.adoptCommittedSingleNode(task));QTRY_COMPARE_WITH_TIMEOUT(installed.size(),1,5000);
    QCOMPARE(installed.at(0).at(2).toBool(),false);
    task.revisionId="revision-5";QVERIFY(ingress.adoptCommittedSingleNode(task));
    QTRY_COMPARE_WITH_TIMEOUT(installed.size(),2,5000);QCOMPARE(installed.at(1).at(2).toBool(),true);
    QTest::qWait(1200);QCOMPARE(oldCalls->load(),1);QCOMPARE(installed.size(),2);
    ingress.stop();
}

void TestForwardHostCapabilities::partitionSessionRequiresCommittedRevision()
{
    using namespace PowerComm::ForwardWire;
    const auto plan=buildRuntimePartitionPlan("project-a","candidate-revision","node-1",1,
        {{"point-1","binding-1","channel-1"}});
    QVERIFY(plan);realtime::PartitionedPointStore store(*plan);
    fw::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=1;
    welcome.expectedConfigRevisions.insert("project-a","previous-revision");
    welcome.negotiatedCapabilities.insert("partitionedPointStreamV1");
    // A node claiming the applied candidate cannot create its own authority.
    QVERIFY(!app::openAuthenticatedPartitionStore(store,welcome,u"candidate-revision"));
    QVERIFY(!store.cursor(plan->partitions.first().partitionId));
    welcome.expectedConfigRevisions["project-a"]="candidate-revision";
    QVERIFY(!app::openAuthenticatedPartitionStore(store,welcome,u"previous-revision"));
    QVERIFY(app::openAuthenticatedPartitionStore(store,welcome,u"candidate-revision"));
    QVERIFY(store.cursor(plan->partitions.first().partitionId));
}

void TestForwardHostCapabilities::isolatedCommittedStartupBypassesLegacyLimit()
{
    using namespace PowerComm::ForwardWire;
    fw::RuntimeModelSource model;model.projectId="project-a";
    for(int i=0;i<80;++i) {
        fw::RuntimeIec104ChannelSource channel;channel.channelId=QString("channel-%1").arg(i);
        channel.nodeId="node-1";channel.name=channel.channelId;channel.protocolId="iec104";
        channel.acquisitionRole=true;channel.enabled=true;channel.configured=true;
        channel.remoteAddress="127.0.0.1";channel.port=quint16(2404+i);model.channels.append(channel);
    }
    QVector<RuntimePartitionInput> inputs;inputs.reserve(100000);
    for(int i=0;i<100000;++i) {
        fw::RuntimePointSource point;point.pointId=QString("point-%1").arg(i);point.name=point.pointId;
        point.type=fw::RuntimePointType::SinglePoint;
        const auto binding=QString("binding-%1").arg(i),channel=model.channels[i%80].channelId;
        point.inputs.append({binding,channel,quint32(i/80+1),1,true});
        inputs.append({point.pointId,binding,channel});model.points.append(std::move(point));
    }
    QString error;auto bundle=fw::FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(model,u"revision-3",1,u"node-1",nullptr,&error);
    QVERIFY2(bundle,qPrintable(error));
    auto plan=buildRuntimePartitionPlan("project-a","revision-3","node-1",1,std::move(inputs));QVERIFY(plan);
    QCOMPARE(runtimePartitionPlanDigest(*plan),bundle->manifest.planSha256);
    auto state=std::make_shared<CommittedRouteFixture>();auto &source=state->source;
    source.runtimeBundle=project::RuntimeBundleArtifact{std::move(*bundle),std::move(*plan),1,{}};
    auto &task=source.task;task.publicationId="publication-1";task.projectId="project-a";task.nodeId="node-1";
    task.revisionId="revision-3";task.initiatedBy="tester";task.sourceRowVersion=1;task.artifactRowVersion=1;
    task.artifactFormat="bundle_v1";task.status=project::PublicationTaskStatus::Completed;
    task.modelSha256=QCryptographicHash::hash(encodeRuntimeBundleManifest(source.runtimeBundle->bundle.manifest),QCryptographicHash::Sha256).toHex();
    task.createdAtUtc=QDateTime::currentDateTimeUtc().addSecs(-1);task.updatedAtUtc=QDateTime::currentDateTimeUtc();
    source.projectRowVersion=1;source.revisionRowVersion=2;
    auto budget=std::make_shared<RuntimeBundleBudget>(RuntimeBundleBudget::MaximumBytes);
    app::ForwardIngress ingress;auto authority=std::make_shared<PartitionAuthorityFixture>();
    QVERIFY(ingress.setIsolatedPartitionAuthorityGuardForTests(partitionAuthority(authority)));
    QVERIFY(ingress.enableIsolatedPartitionTransportForTests());
    QVERIFY(ingress.setIsolatedCommittedBundleRepositoryForTests([state]() -> std::unique_ptr<project::IPublicationTaskRepository> {
        if(state->throwFactory)throw std::runtime_error("fixture failure");
        return std::make_unique<CommittedRouteRepository>(state);
    },budget));
    int legacyReads=0;
    auto legacy=[&](QStringView,QStringView,QStringView,QString*)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>> {
        ++legacyReads;return std::nullopt;
    };
    const auto prepare=[&] {return ingress.loadIsolatedCommittedPartitionRouteForTests("publication-1","project-a","node-1","revision-3",1);};
    QSignalSpy loaded(&ingress,&app::ForwardIngress::isolatedCommittedPartitionRouteLoaded);
    state->throwFactory=true;QVERIFY(prepare());QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(!loaded.takeFirst()[1].toBool());
    QVERIFY(!ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,legacy));QCOMPARE(legacyReads,0);
    state->throwFactory=false;QVERIFY(prepare());
    QVERIFY(!ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,legacy));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,120000);QVERIFY(loaded.takeFirst()[1].toBool());
    QVERIFY(!ingress.start(settings(m_directory.path()),{{"project-a","wrong-revision"}},&error,legacy));QCOMPARE(legacyReads,0);
    QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,legacy),qPrintable(error));
    QCOMPARE(legacyReads,0);auto store=ingress.partitionedPointStore(u"node-1",u"project-a");QVERIFY(store);
    QCOMPARE(store->status().partitions,80);const auto read=store->read({"point-99999"});QVERIFY(read);
    QCOMPARE(read->points.size(),1);QVERIFY(!read->points[0].value);
    ingress.stop();QVERIFY(!ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,legacy));
    QCOMPARE(legacyReads,0);
}

void TestForwardHostCapabilities::isolatedCommittedBundleAssemblyFencesAndRetries()
{
    using namespace PowerComm::ForwardWire;
    fw::RuntimeModelSource model;model.projectId="project-a";
    fw::RuntimeIec104ChannelSource channel;channel.channelId="channel-1";channel.nodeId="node-1";
    channel.name="source";channel.protocolId="iec104";channel.acquisitionRole=true;channel.enabled=true;
    channel.configured=true;channel.remoteAddress="127.0.0.1";channel.port=2404;model.channels.append(channel);
    fw::RuntimePointSource point;point.pointId="point-1";point.name="point";point.type=fw::RuntimePointType::SinglePoint;
    point.inputs.append({"binding-1","channel-1",1,1,true});model.points.append(point);
    QString error;auto bundle=fw::FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(model,u"revision-3",1,u"node-1",nullptr,&error);
    QVERIFY2(bundle,qPrintable(error));
    auto state=std::make_shared<CommittedRouteFixture>();auto &source=state->source;
    source.runtimeBundle=project::RuntimeBundleArtifact{*bundle,*fw::FrameworkAppRuntimeModelBuilder{}.validatedBundlePlan(*bundle),1,{}};
    auto &task=source.task;task.publicationId="publication-1";task.projectId="project-a";task.nodeId="node-1";
    task.revisionId="revision-3";task.initiatedBy="tester";task.sourceRowVersion=1;task.artifactRowVersion=1;
    task.artifactFormat="bundle_v1";task.status=project::PublicationTaskStatus::Completed;
    task.modelSha256=QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex();
    task.createdAtUtc=QDateTime::currentDateTimeUtc().addSecs(-1);task.updatedAtUtc=QDateTime::currentDateTimeUtc();
    source.projectRowVersion=1;source.revisionRowVersion=2;
    auto budget=std::make_shared<RuntimeBundleBudget>(RuntimeBundleBudget::MaximumBytes);
    {
        app::ForwardIngress denied;QVERIFY(denied.enableIsolatedPartitionTransportForTests());
        QVERIFY(denied.setIsolatedCommittedBundleRepositoryForTests([state]() -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<CommittedRouteRepository>(state);
        },budget));
        QVERIFY(!denied.loadIsolatedCommittedPartitionRouteForTests("publication-1","project-a","node-1","revision-3",1));
        QVERIFY(!denied.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,bindingsLoader()));
        denied.stop();
    }
    app::ForwardIngress ingress;
    auto authority=std::make_shared<PartitionAuthorityFixture>();
    QVERIFY(ingress.setIsolatedPartitionAuthorityGuardForTests(partitionAuthority(authority)));
    QVERIFY(ingress.setIsolatedCommittedBundleRepositoryForTests([state]() -> std::unique_ptr<project::IPublicationTaskRepository> {
        if(state->throwFactory)throw std::runtime_error("fixture failure");
        return std::make_unique<CommittedRouteRepository>(state);
    },budget));
    const auto start=[&] {
        if(!ingress.enableIsolatedPartitionTransportForTests())return false;
        return ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,
            [](QStringView,QStringView,QStringView,QString*)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>> {
                return QHash<QString,fw::TrustedSnapshotBinding>{};
            });
    };
    quint64 routeVersion=1;
    const auto load=[&] {return ingress.loadIsolatedCommittedPartitionRouteForTests("publication-1","project-a","node-1","revision-3",routeVersion);};
    QSignalSpy loaded(&ingress,&app::ForwardIngress::isolatedCommittedPartitionRouteLoaded);
    QVERIFY2(start(),qPrintable(error));
    state->stampValid=false;QVERIFY(load());QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(!loaded.takeFirst()[1].toBool());
    QVERIFY(!ingress.partitionedPointStore(u"node-1",u"project-a"));
    state->stampValid=true;state->throwFactory=true;QVERIFY(load());QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(!loaded.takeFirst()[1].toBool());
    state->throwFactory=false;
    state->block=true;state->entered=false;QVERIFY(load());QTRY_VERIFY_WITH_TIMEOUT(state->entered.load(),5000);
    authority->invalidate();state->release.release();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(!loaded.takeFirst()[1].toBool());
    QVERIFY(!ingress.partitionedPointStore(u"node-1",u"project-a"));
    state->block=false;authority->renew();++routeVersion;
    QTest::qWait(150); // allow the fenced worker's bounded expiry pass to drain
    QVERIFY(load());QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(loaded.takeFirst()[1].toBool());
    QVERIFY(ingress.partitionedPointStore(u"node-1",u"project-a"));
    ingress.stop();QVERIFY2(start(),qPrintable(error));
    state->block=true;state->entered=false;QVERIFY(load());QTRY_VERIFY_WITH_TIMEOUT(state->entered.load(),5000);
    std::thread release([state]{QThread::msleep(50);state->release.release();});
    ingress.stop();release.join();QCoreApplication::processEvents();QCOMPARE(loaded.size(),0);
    state->block=false;QVERIFY2(start(),qPrintable(error));QVERIFY(load());
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(loaded.takeFirst()[1].toBool());
    QVERIFY(ingress.partitionedPointStore(u"node-1",u"project-a"));ingress.stop();
}

void TestForwardHostCapabilities::disabledRawWriterCannotAdvertisePersistence(){
    app::AppConfig::IdentitySettings config;
    QVERIFY(!app::createMySqlRecoveryObservationPersister(config,{}));
    config.enabled=true;QVERIFY(!app::createMySqlRecoveryObservationPersister(config,{}));
}

void TestForwardHostCapabilities::rawTransportGlobalBudgetCountsInFlightWork_data(){
    QTest::addColumn<bool>("fullGroups");
    QTest::newRow("legacy-single-frame-budget")<<false;
    QTest::newRow("four-full-frames-while-prior-worker-is-busy")<<true;
}
void TestForwardHostCapabilities::rawTransportGlobalBudgetCountsInFlightWork(){
    QFETCH(bool,fullGroups);
    namespace R=PowerComm::ForwardWire::Recovery;
    auto config=settings(m_directory.path());config.registrations.clear();QList<QSslCertificate> trusted;
    for(int i=0;i<5;++i){const auto name=QStringLiteral("raw-budget-%1").arg(i);QVERIFY(certificate(m_directory.path(),name));
        const auto certificate=cert(m_directory.path(),name);trusted.append(certificate);
        app::AppConfig::ForwardIngressSettings::Registration registration;registration.nodeId=QStringLiteral("node-%1").arg(i);
        registration.machineIdentityId=QStringLiteral("machine-%1").arg(i);registration.projectIds={"project-a"};
        registration.certificateSha256=QCryptographicHash::hash(certificate.toDer(),QCryptographicHash::Sha256).toHex();config.registrations.append(registration);}
    QFile ca(m_directory.filePath("raw-budget-ca.crt"));QVERIFY(ca.open(QIODevice::WriteOnly));for(const auto &certificate:trusted)ca.write(certificate.toPem());ca.close();config.caCertificatePath=ca.fileName();
    QSemaphore gate;std::atomic_int writes=0,fullCommits=0,persistedRecords=0;std::atomic_bool validGroups=true;app::ForwardIngress ingress;
    struct Release {QSemaphore &gate;~Release(){gate.release(32);}} release{gate};
    if(fullGroups){QVERIFY(ingress.setRecoveryObservationGroupPersister([&](const R::ValidatedGroup &group)->app::RecoveryObservationInputResult{
        if(writes.fetch_add(1)==0)gate.acquire();
        bool valid=group.frameCount()<=R::MaximumGroupFrames&&group.recordCount()<=R::MaximumGroupRecords&&group.encodedSize()<=R::MaximumGroupBytes;
        qsizetype size=0;for(const auto &member:group.frames()){valid=valid&&R::batch(member.object());size+=member.encodedSize();}
        validGroups.store(validGroups.load()&&valid&&size==group.encodedSize());persistedRecords+=int(group.recordCount());
        if(group.frameCount()==4&&group.recordCount()==4096)++fullCommits;
        return alarm::RecoveryObservationReceipt{group.streamId(),"checkpoint",group.records().last().toObject()["sequence"].toString().toULongLong()+1,1};
    }));}else{QVERIFY(ingress.setRecoveryObservationPersister([&](const QByteArray &payload)->std::optional<alarm::RecoveryObservationReceipt>{
        const auto batch=QJsonDocument::fromJson(payload).object();if(writes.fetch_add(1)==0)gate.acquire();
        return alarm::RecoveryObservationReceipt{batch["streamId"].toString(),"checkpoint",batch["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1,1};
    }));}QString error;QVERIFY2(ingress.start(config,{{"project-a","revision-3"}},&error,bindingsLoader()),qPrintable(error));
    std::vector<std::unique_ptr<QSslSocket>> clients;QList<quint64> epochs;
    for(int i=0;i<5;++i){auto socket=std::make_unique<QSslSocket>();socket->setSslConfiguration(configuration(m_directory.path(),QStringLiteral("raw-budget-%1").arg(i),{cert(m_directory.path(),"localhost")}));
        socket->connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY(socket->isEncrypted());
        auto greeting=QJsonDocument::fromJson(hello(false)).object();greeting["nodeId"]=QStringLiteral("node-%1").arg(i);greeting["machineIdentityId"]=QStringLiteral("machine-%1").arg(i);
        auto caps=greeting["capabilities"].toArray();caps.append("recoveryObservationsV1");caps.append(R::TransportCapability);greeting["capabilities"]=caps;
        if(fullGroups)greeting["maxBatchBytes"]=int(R::MaximumBatchBytes);
        socket->write(frame(bytes(greeting)));QByteArray received;const auto welcome=QJsonDocument::fromJson(takeFrame(socket.get(),&received)).object();QCOMPARE(welcome["messageType"],QJsonValue("ForwardWelcome"));
        QCOMPARE(welcome["maxBatchBytes"],greeting["maxBatchBytes"]);
        epochs.append(welcome["sessionEpoch"].toString().toULongLong());clients.push_back(std::move(socket));}
    qsizetype chargedBytes=0;
    for(int i=0;i<5;++i){QByteArray payloads;const auto node=QStringLiteral("node-%1").arg(i),stream=QStringLiteral("raw-%1").arg(i);
        const QJsonObject context{{"projectId","project-a"},{"nodeId",node},{"configRevision","revision-3"},{"captureId","capture"},{"monotonicEpoch","epoch"}};
        for(quint64 frameIndex=0;frameIndex<quint64(i==4?1:4);++frameIndex){
            QJsonArray rows;const quint64 count=fullGroups?1024:1;
            for(quint64 offset=0;offset<count;++offset){const auto n=frameIndex*count+offset+1;auto point=QJsonDocument::fromJson(snapshotFrames().payloads[1]).object()["points"].toArray()[0].toObject();point["sequence"]=QString::number(n);
                rows.append(QJsonObject{{"schemaVersion",1},{"streamId",stream},{"sequence",QString::number(n)},{"context",context},{"kind",n==1?"gap":"observation"},{"storeSequence",QString::number(n==1?0:n)},{"monotonicNanos",QString::number(n==1?0:n*100)},{"point",n==1?QJsonValue(QJsonValue::Null):QJsonValue(point)},{"reason",n==1?"captureStarted":""}});}
            const QJsonObject batch{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","RecoveryObservationBatch"},{"projectId","project-a"},{"nodeId",node},{"instanceId","instance-1"},{"configRevision","revision-3"},{"sessionEpoch",QString::number(epochs[i])},{"streamId",stream},{"records",rows}};QVERIFY(R::batch(batch));
            // Charge the actual frame, including whitespace discarded by JSON
            // decoding, rather than the validated value's compact byte count.
            // Full 1024-row frames stay below the original 1 MiB admission
            // cap while still proving accounting includes legal whitespace.
            const auto payload=fullGroups?R::encode(batch)+QByteArray(" "):QJsonDocument(batch).toJson(QJsonDocument::Indented);
            QVERIFY(payload.size()>R::encode(batch).size());QVERIFY(payload.size()<=R::MaximumBatchBytes);chargedBytes+=payload.size();payloads+=frame(payload);}
        clients[size_t(i)]->write(payloads);clients[size_t(i)]->flush();
        if(i<4){QTRY_COMPARE(ingress.observationTransportStats()["pendingFrames"].toInt(),(i+1)*4);
            QCOMPARE(ingress.observationTransportStats()["pendingBytes"].toInteger(),chargedBytes);}
    }
    QTRY_COMPARE(clients[4]->state(),QAbstractSocket::UnconnectedState);QCOMPARE(ingress.observationTransportStats()["overflows"].toString(),QString("1"));
    QCOMPARE(ingress.observationTransportStats()["peakFrames"].toInt(),16);QVERIFY(ingress.observationTransportStats()["peakBytes"].toInteger()<=R::MaximumPendingBytes);
    gate.release();QTRY_COMPARE(ingress.observationTransportStats()["pendingFrames"].toInt(),0);
    QCOMPARE(ingress.observationTransportStats()["pendingBytes"].toInteger(),0);
    if(fullGroups){QVERIFY(validGroups.load());QCOMPARE(persistedRecords.load(),16*1024);QVERIFY(fullCommits.load()>=3);
        QCOMPARE(ingress.observationTransportStats()["committedFrames"].toString(),QString("16"));}
    else QCOMPARE(writes.load(),4);ingress.stop();
}

void TestForwardHostCapabilities::rawTransportWindowsAndGroupCommit_data(){
    QTest::addColumn<int>("mode");
    QTest::newRow("four-frames-one-commit-cumulative-ack")<<0;
    QTest::newRow("failed-group-no-ack")<<1;
    QTest::newRow("fifth-unacknowledged-frame-rejected")<<2;
    QTest::newRow("legacy-transport-rejected")<<3;
    QTest::newRow("1024-row-transaction-budget")<<4;
    QTest::newRow("one-MiB-transaction-budget")<<5;
    QTest::newRow("old-completion-cannot-ack-replacement-session")<<6;
    QTest::newRow("schema2-archival-without-live-mono-capability")<<7;
    QTest::newRow("mixed-capture-rejected-before-persistence")<<8;
    QTest::newRow("unpublished-source-deferral-is-not-ack-and-keeps-other-streams")<<9;
    QTest::newRow("deferred-stream-budget-64")<<10;
    QTest::newRow("typed-group-failure-no-ack")<<11;
    QTest::newRow("typed-group-old-completion-cannot-ack-replacement")<<12;
    QTest::newRow("typed-group-original-frames-cumulative-ack")<<13;
}
void TestForwardHostCapabilities::rawTransportWindowsAndGroupCommit(){
    QFETCH(int,mode);namespace R=PowerComm::ForwardWire::Recovery;
    const bool failure=mode==1||mode==11,replacementCase=mode==6||mode==12;
    const bool gated=mode==0||failure||replacementCase||mode==13;
    std::atomic_int writes=0,records=0;std::atomic_bool withinBudget=true;QSemaphore gate;
    std::atomic<QThread *> bindingThread{nullptr}, observationThread{nullptr};
    // Bounded wait also guarantees teardown can join after an assertion fails.
    app::ForwardIngress ingress;
    const auto outcome=[&](const QString &stream,const QJsonArray &rows)->app::RecoveryObservationInputResult{
        observationThread.store(QThread::currentThread());
        ++writes;records+=rows.size();if(gated)gate.tryAcquire(1,2000);
        if(mode==10||(mode==9&&stream==QString("raw-stream")))return app::RecoveryObservationInputResult::deferPublishedSource();
        if(failure)return std::nullopt;
        return alarm::RecoveryObservationReceipt{stream,"durable-checkpoint",rows.last().toObject()["sequence"].toString().toULongLong()+1,1};
    };
    if(mode>=11){QVERIFY(ingress.setRecoveryObservationGroupPersister([&](const R::ValidatedGroup &input)->app::RecoveryObservationInputResult{
        bool valid=input.frameCount()<=4&&input.recordCount()<=4096&&input.encodedSize()<=R::MaximumGroupBytes;
        qsizetype total=0;for(const auto &original:input.frames()){valid=valid&&R::batch(original.object());total+=original.encodedSize();}
        withinBudget.store(withinBudget.load()&&valid&&total==input.encodedSize());
        return outcome(input.streamId(),input.records());
    }));}else{QVERIFY(ingress.setValidatedRecoveryObservationPersister([&](const R::ValidatedBatch &input)->app::RecoveryObservationInputResult{
        const auto &batch=input.object();const auto rows=batch["records"].toArray();
        withinBudget.store(withinBudget.load()&&R::batch(batch)&&rows.size()<=1024
            &&input.encodedSize()==R::encode(batch).size()&&input.encodedSize()<=R::MaximumBatchBytes);
        return outcome(batch["streamId"].toString(),rows);
    }));}
    const auto load = [&](QStringView project, QStringView node, QStringView revision, QString *error) {
        bindingThread.store(QThread::currentThread());
        return bindingsLoader()(project, node, revision, error);
    };
    QString error;QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,load),qPrintable(error));
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto greeting=QJsonDocument::fromJson(hello(false)).object();auto capabilities=greeting["capabilities"].toArray();
    capabilities.append("recoveryObservationsV1");if(mode!=3)capabilities.append(R::TransportCapability);
    greeting["capabilities"]=capabilities;greeting["maxBatchBytes"]=int(R::MaximumBatchBytes);client.write(frame(bytes(greeting)));
    QByteArray received;
    if(mode==3){QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(writes.load(),0);ingress.stop();return;}
    auto welcome=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QCOMPARE(welcome["messageType"],QJsonValue("ForwardWelcome"));
    QTRY_VERIFY(ingress.activeSession(u"node-1"));
    const auto epoch=ingress.activeSession(u"node-1")->welcome()->sessionEpoch;
    const QJsonObject context{{"projectId","project-a"},{"nodeId","node-1"},{"configRevision","revision-3"},{"captureId","capture-raw"},{"monotonicEpoch","raw-epoch"}};
    const auto makeBatch=[&](quint64 first,int count,quint64 sessionEpoch){
        QJsonArray rows;for(int i=0;i<count;++i){const auto sequence=first+quint64(i);
            auto point=QJsonDocument::fromJson(snapshotFrames().payloads[1]).object()["points"].toArray()[0].toObject();
            point["sequence"]=QString::number(sequence);if(mode==5)point["value"]=QJsonObject{{"kind","text"},{"value",QString(4000,'x')}};
            rows.append(QJsonObject{{"schemaVersion",1},{"streamId","raw-stream"},{"sequence",QString::number(sequence)},{"context",context},
                {"kind",sequence==1?"gap":"observation"},{"storeSequence",QString::number(sequence==1?0:sequence)},
                {"monotonicNanos",QString::number(sequence==1?0:sequence*100)},{"point",sequence==1?QJsonValue(QJsonValue::Null):QJsonValue(point)},
                {"reason",sequence==1?"captureStarted":""}});}
        if(mode==7)for(qsizetype i=0;i<rows.size();++i){auto r=rows[i].toObject();r["schemaVersion"]=2;r["fence"]=QJsonValue::Null;rows[i]=r;}
        return QJsonObject{{"protocolVersion","1"},{"schemaVersion",mode==7?2:1},{"messageType","RecoveryObservationBatch"},{"projectId","project-a"},
            {"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},{"sessionEpoch",QString::number(sessionEpoch)},{"streamId","raw-stream"},{"records",rows}};
    };
    if(mode==9||mode==10){
        const auto differentStream=[&](QString stream){auto b=makeBatch(1,1,epoch);b["streamId"]=stream;auto rows=b["records"].toArray();auto r=rows[0].toObject();r["streamId"]=stream;auto c=r["context"].toObject();c["captureId"]=stream;r["context"]=c;rows[0]=r;b["records"]=rows;return b;};
        if(mode==10){
            for(int i=0;i<65;++i){const auto b=differentStream(QStringLiteral("deferred-%1").arg(i));QVERIFY(R::batch(b));client.write(frame(bytes(b)));client.flush();
                if(i<64){const auto notice=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QVERIFY(R::validDeferred(notice));QVERIFY(!R::ack(notice));}
            }
            QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(writes.load(),65);QCOMPARE(ingress.observationTransportStats()["failures"].toString(),QString("1"));ingress.stop();return;
        }
        client.write(frame(bytes(makeBatch(1,1,epoch))));
        const auto notice=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QVERIFY(R::validDeferred(notice));QVERIFY(!R::ack(notice));QCOMPARE(writes.load(),1);
        for(quint64 seq=2;seq<=4;++seq)client.write(frame(bytes(makeBatch(seq,1,epoch))));
        const auto next=differentStream("published-stream");QVERIFY(R::batch(next));client.write(frame(bytes(next)));
        const auto ack=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QVERIFY(R::ack(ack));QCOMPARE(ack["streamId"],QJsonValue("published-stream"));
        QCOMPARE(writes.load(),2);QCOMPARE(ingress.observationTransportStats()["deferredFrames"].toString(),QString("4"));QCOMPARE(ingress.observationTransportStats()["pendingFrames"].toInt(),0);
        QVERIFY(client.state()==QAbstractSocket::ConnectedState);
        client.write(frame(bytes(makeBatch(5,1,epoch))));QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(writes.load(),2);ingress.stop();return;
    }
    if(mode==8){
        auto invalid=makeBatch(1,2,epoch);auto rows=invalid["records"].toArray();auto r=rows[1].toObject();auto changedContext=r["context"].toObject();changedContext["captureId"]="other-capture";r["context"]=changedContext;rows[1]=r;invalid["records"]=rows;
        QVERIFY(!R::batch(invalid));client.write(frame(bytes(invalid)));QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(writes.load(),0);ingress.stop();return;
    }
    const int rowsPerFrame=mode==4?512:mode==5?150:1;
    QByteArray sent;for(int i=0;i<(mode==2?5:4);++i){const auto b=makeBatch(1+quint64(i*rowsPerFrame),rowsPerFrame,epoch);QVERIFY(R::batch(b));sent+=frame(bytes(b));}
    QCOMPARE(client.write(sent),qint64(sent.size()));client.flush();
    if(mode==2){QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(ingress.observationTransportStats()["overflows"].toString(),QString("1"));QTRY_COMPARE(ingress.observationTransportStats()["pendingFrames"].toInt(),0);ingress.stop();return;}
    if(gated){
        QTRY_COMPARE(writes.load(),1);
        QCOMPARE(client.bytesAvailable(),qint64(0));
        QVERIFY(bindingThread.load() && observationThread.load());
        QVERIFY(observationThread.load() != bindingThread.load());
        QVERIFY(observationThread.load() != QThread::currentThread());
    }
    if(replacementCase){
        client.abort();QSslSocket replacement;replacement.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
        replacement.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY(replacement.isEncrypted());
        replacement.write(frame(bytes(greeting)));QByteArray replacementReceived;QCOMPARE(QJsonDocument::fromJson(takeFrame(&replacement,&replacementReceived)).object()["messageType"],QJsonValue("ForwardWelcome"));
        QTRY_VERIFY(ingress.activeSession(u"node-1")&&ingress.activeSession(u"node-1")->welcome()->sessionEpoch!=epoch);
        gate.release();QTRY_COMPARE(ingress.observationTransportStats()["pendingFrames"].toInt(),0);QTest::qWait(20);QCOMPARE(replacement.bytesAvailable(),qint64(0));
        const auto newEpoch=ingress.activeSession(u"node-1")->welcome()->sessionEpoch;
        replacement.write(frame(bytes(makeBatch(1,1,newEpoch))));gate.release();
        const auto ack=QJsonDocument::fromJson(takeFrame(&replacement,&replacementReceived)).object();QVERIFY(R::ack(ack));QCOMPARE(ack["sessionEpoch"],QJsonValue(QString::number(newEpoch)));ingress.stop();return;
    }
    gate.release();
    if(failure){QTRY_COMPARE(client.state(),QAbstractSocket::UnconnectedState);QCOMPARE(ingress.observationTransportStats()["failures"].toString(),QString("1"));QCOMPARE(ingress.observationTransportStats()["committedFrames"].toString(),QString("0"));QVERIFY(withinBudget.load());ingress.stop();return;}
    const int expectedGroups=mode==4?2:mode==5?4:1;
    quint64 next=0;for(int i=0;i<expectedGroups;++i){const auto ack=QJsonDocument::fromJson(takeFrame(&client,&received)).object();QVERIFY(R::ack(ack));QVERIFY(ack["nextSequence"].toString().toULongLong()>next);next=ack["nextSequence"].toString().toULongLong();}
    QCOMPARE(next,quint64(4*rowsPerFrame+1));QTRY_COMPARE(writes.load(),expectedGroups);QCOMPARE(records.load(),4*rowsPerFrame);QVERIFY(withinBudget.load());
    QCOMPARE(ingress.observationTransportStats()["committedFrames"].toString(),QString("4"));QCOMPARE(ingress.observationTransportStats()["pendingFrames"].toInt(),0);ingress.stop();
}

void TestForwardHostCapabilities::initTestCase()
{
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS runtime and OpenSSL certificate tool are required");
    QVERIFY(m_directory.isValid());
    QVERIFY(certificate(m_directory.path(), "localhost"));
    QVERIFY(certificate(m_directory.path(), "client"));
}



void TestForwardHostCapabilities::actualForwardChannelStateFlowsThroughAuthenticatedIngress(){
    namespace source=PowerCommForwarder::Scada;using namespace PowerComm::App;
    QTcpServer portProbe;QVERIFY(portProbe.listen(QHostAddress::LocalHost,0));const auto port=portProbe.serverPort();portProbe.close();
    PowerComm::Iec104::Iec104Server device;device.setPointValue(200,1,false,0);device.start("127.0.0.1",port);
    ProjectModel model;ChannelDefinition channel;channel.id={"channel-1"};channel.name="input";
    Iec104ClientConfig config;config.remoteAddress="127.0.0.1";config.port=port;config.autoReconnect=false;config.automaticGeneralInterrogation=false;channel.config=config;model.channels={channel};
    PointDefinition point;point.id={"point-1"};point.name="source";point.kind=PointKind::Status;point.valueType=ValueType::Boolean;model.points={point};
    PointBinding binding;binding.id={"binding-1"};binding.pointId=point.id;binding.channelId=channel.id;binding.address=Iec104Address{200,1};model.bindings={binding};
    const auto encoded=ProjectModelJsonCodec::encode(model);QVERIFY(encoded);
    source::PrepareConfig prepared;prepared.context={"project-a","node-1","instance-1",7,"publication-1","revision-3",QCryptographicHash::hash(encoded.value(),QCryptographicHash::Sha256).toHex()};prepared.projectModelJson=encoded.value();
    const auto path=m_directory.filePath("channel-applied.json");QVERIFY(source::ManagedConfigSnapshotStore(path).save(prepared));
    source::ManagedConfigService service(5000,path);QSignalSpy restored(&service,&source::ManagedConfigService::restored);QVERIFY(service.restore(u"node-1"));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(),1,5000);QVERIFY(restored[0][0].toBool());
    QTRY_COMPARE_WITH_TIMEOUT(service.runtime().channelManager()->state(channel.id),ChannelState::Running,5000);
    app::ForwardIngress ingress;int channelCallbacks=0;
    ingress.setChannelObserver([&](const QString &project,const QString &revision,const QString &node){QCOMPARE(project,QString("project-a"));QCOMPARE(revision,QString("revision-3"));QCOMPARE(node,QString("node-1"));++channelCallbacks;});
    QVERIFY(ingress.setSupportedOptionalCapabilities({"channelStateV1"}));QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,
        [](QStringView,QStringView,QStringView,QString*)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>>{return QHash<QString,fw::TrustedSnapshotBinding>{{"point-1",{"binding-1","channel-1","iec104","singlePoint"}}};}),qPrintable(error));
    source::ManagedScadaTlsClient client;source::ForwardHello h;h.nodeId="node-1";h.instanceId="instance-1";h.machineIdentityId="machine-1";h.mode=source::ForwardMode::Managed;
    h.appliedConfigRevision="revision-3";h.capabilities={"capabilityNegotiationV1","channelStateV1"};h.maxBatchBytes=4096;
    QVERIFY(client.connectToScada("127.0.0.1",ingress.listeningPort(),"localhost",configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}),h,&service));
    const auto read=[&]{return ingress.channelState(u"node-1",u"project-a",u"revision-3",u"channel-1");};
    const auto reported=[&]{return read()["evidence"].toObject()["channel"].toObject();};
    QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),5000);QCOMPARE(reported()["state"],QJsonValue("running"));
    const auto firstGeneration=reported()["generation"].toString().toULongLong();QVERIFY(firstGeneration);
    device.stop();QTRY_COMPARE_WITH_TIMEOUT(reported()["state"],QJsonValue("disconnected"),5000);
    QVERIFY(service.runtime().channelManager()->stop(channel.id));QTRY_COMPARE_WITH_TIMEOUT(reported()["state"],QJsonValue("stopped"),5000);
    device.start("127.0.0.1",port);QVERIFY(service.runtime().channelManager()->start(channel.id));QTRY_COMPARE_WITH_TIMEOUT(reported()["state"],QJsonValue("running"),5000);
    QVERIFY(reported()["generation"].toString().toULongLong()>firstGeneration);QVERIFY(ingress.channelStateStats().entries==1);QVERIFY(channelCallbacks>=4);
    client.disconnectFromScada();QTRY_COMPARE_WITH_TIMEOUT(read()["reason"],QJsonValue("session_unavailable"),3000);
    QVERIFY(service.runtime().stop());device.stop();ingress.stop();QCOMPARE(read()["status"],QJsonValue("unknown"));
}
void TestForwardHostCapabilities::channelObservationsAreNegotiatedScopedAndInvalidated_data(){
    QTest::addColumn<int>("mode");
    const QStringList names{"valid-and-config-query","unnegotiated","wrong-project","wrong-revision","wrong-node","wrong-epoch","unpublished-channel","extra-field","duplicate-sequence","regressed-generation","regressed-after-unavailable","wrong-instance","numeric-sequence","host-budget-no-negotiation","incomplete-channel-set","expired-probe-discarded","unknown-probe-discarded"};
    for(int i=0;i<names.size();++i)QTest::newRow(qPrintable(names[i]))<<i;
}
void TestForwardHostCapabilities::channelObservationsAreNegotiatedScopedAndInvalidated(){
    QFETCH(int,mode);app::ForwardIngress ingress;
    if(mode!=1)QVERIFY(ingress.setSupportedOptionalCapabilities({"channelStateV1"}));
    QString error;auto loader=bindingsLoader();
    if(mode==13||mode==14)loader=[mode](QStringView,QStringView,QStringView,QString*)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>>{
        QHash<QString,fw::TrustedSnapshotBinding> result;const int count=mode==13?1025:2;
        for(int i=0;i<count;++i)result.insert(QString("point-%1").arg(i),{QString("binding-%1").arg(i),QString("channel-%1").arg(i),"iec104","doublePoint"});return result;
    };
    QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,loader),qPrintable(error));
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto h=QJsonDocument::fromJson(hello()).object();auto caps=h["capabilities"].toArray();caps.append("channelStateV1");caps.append("configStateQuery");h["capabilities"]=caps;
    client.write(frame(bytes(h)));QByteArray received;QVERIFY(!takeFrame(&client,&received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"),5000);auto session=ingress.activeSession(u"node-1");const auto epoch=session->welcome()->sessionEpoch;
    if(mode==13)QVERIFY(!session->welcome()->negotiatedCapabilities.contains("channelStateV1"));
    const auto read=[&]{return ingress.channelState(u"node-1",u"project-a",u"revision-3",u"channel-1");};
    QCOMPARE(read()["status"],QJsonValue("unknown"));
    auto nextProbe=[&]{const auto o=QJsonDocument::fromJson(takeFrame(&client,&received)).object();return PowerComm::ForwardWire::validChannelStateRequest(o)?o["requestId"].toString():QString{};};
    const auto initialProbe=(mode==1||mode==13)?QString("11111111-2222-4333-8444-555555555555"):nextProbe();QVERIFY(!initialProbe.isEmpty());
    QJsonObject b{{"requestId",initialProbe},{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ChannelStateBatch"},{"projectId","project-a"},{"nodeId","node-1"},
        {"instanceId","instance-1"},{"sessionEpoch",QString::number(epoch)},{"configRevision","revision-3"},{"sequence","1"},
        {"sampledTime",QJsonObject{{"seconds","100"},{"nanos",123}}},
        {"channels",QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","2"},{"state","running"}}}}};
    if(mode>=8&&mode<=10){client.write(frame(bytes(b)));QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),2000);b["requestId"]=nextProbe();}
    if(mode==2)b["projectId"]="other";if(mode==3)b["configRevision"]="other";if(mode==4)b["nodeId"]="other";if(mode==5)b["sessionEpoch"]=QString::number(epoch+1);
    if(mode==6){auto rows=b["channels"].toArray();auto row=rows[0].toObject();row["channelId"]="not-published";rows[0]=row;b["channels"]=rows;}
    if(mode==7)b["approved"]=true;if(mode==11)b["instanceId"]="old-instance";if(mode==12)b["sequence"]=1;
    if(mode==9||mode==10){
        auto rows=b["channels"].toArray();auto row=rows[0].toObject();row["generation"]="1";rows[0]=row;b["channels"]=rows;b["sequence"]="2";
        if(mode==10){auto unavailable=b;auto zero=row;zero["generation"]="0";zero["state"]="unavailable";unavailable["channels"]=QJsonArray{zero};
            client.write(frame(bytes(unavailable)));QTRY_COMPARE_WITH_TIMEOUT(read()["evidence"].toObject()["channel"].toObject()["state"],QJsonValue("unavailable"),2000);b["sequence"]="3";b["requestId"]=nextProbe();}
    }
    if(mode==15||mode==16){
        if(mode==15)QTest::qWait(2200);else b["requestId"]="aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
        client.write(frame(bytes(b)));QTest::qWait(50);QVERIFY(ingress.activeSession(u"node-1"));QCOMPARE(read()["status"],QJsonValue("unknown"));
        b["requestId"]=mode==15?nextProbe():initialProbe;b["sequence"]="2";client.write(frame(bytes(b)));
        QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),2000);
        if(mode==15)QVERIFY(ingress.channelStateStats().probeTimeouts>0);ingress.stop();return;
    }
    client.write(frame(bytes(b)));
    if(mode){QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"),3000);QVERIFY(read()["status"]!=QJsonValue("current"));ingress.stop();return;}
    QTRY_COMPARE_WITH_TIMEOUT(read()["status"],QJsonValue("current"),2000);QCOMPARE(read()["evidence"].toObject()["sampledTime"].toObject()["nanos"],QJsonValue(123));
    QVERIFY(ingress.channelState(u"node-1",u"project-a",u"other",u"channel-1")["status"]==QJsonValue("unknown"));
    fw::ConfigStateQuery query;query.requestId="query-channel";query.projectId="project-a";query.nodeId="node-1";query.instanceId="instance-1";query.sessionEpoch=epoch;
    QVERIFY(session->queryConfigState(query));QCOMPARE(read()["reason"],QJsonValue("configuration_changed"));
    b["sequence"]="2";client.write(frame(bytes(b)));QTest::qWait(50);QCOMPARE(read()["reason"],QJsonValue("configuration_changed"));
    client.abort();QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"),3000);QCOMPARE(read()["status"],QJsonValue("stale"));
    ingress.stop();QCOMPARE(read()["status"],QJsonValue("unknown"));
}
void TestForwardHostCapabilities::tlsSessionUsesExplicitHostCapabilities_data()
{
    QTest::addColumn<QStringList>("supported");
    QTest::addColumn<QStringList>("expected");
    QTest::newRow("default-host-supports-no-optionals")
        << QStringList{} << QStringList{"capabilityNegotiationV1"};
    QTest::newRow("host-enables-only-simulation")
        << QStringList{"controlSimulationV1"}
        << QStringList{"capabilityNegotiationV1", "controlSimulationV1"};
    QTest::newRow("host-enables-iec61850")
        << QStringList{"iec61850DataV1", "iec61850ResourcesV1"}
        << QStringList{"capabilityNegotiationV1", "iec61850DataV1", "iec61850ResourcesV1"};
    QTest::newRow("host-explicitly-enables-all-extensions")
        << QStringList{"alarmRecoveryAnchorV1", "controlSimulationV1", "iec61850DataV1", "iec61850ResourcesV1"}
        << QStringList{"capabilityNegotiationV1", "alarmRecoveryAnchorV1", "controlSimulationV1",
            "iec61850DataV1", "iec61850ResourcesV1"};
}

void TestForwardHostCapabilities::tlsSessionUsesExplicitHostCapabilities()
{
    QFETCH(QStringList, supported);
    QFETCH(QStringList, expected);
    const auto clientCertificate = cert(m_directory.path(), "client");
    const auto fingerprint = QCryptographicHash::hash(clientCertificate.toDer(), QCryptographicHash::Sha256).toHex();
    transport::QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), "localhost", {clientCertificate})));
    QPointer<fw::ForwardTlsSession> session;
    connect(&server, &transport::QtTlsFrameServer::peerConnected, &server, [&](auto *connection) {
        session = new fw::ForwardTlsSession(connection,
            [fingerprint, supported](QByteArrayView candidate) -> std::optional<fw::TrustedForwardPeer> {
                if (candidate != fingerprint) return std::nullopt;
                fw::TrustedForwardPeer peer;
                peer.registration = {"node-1", "machine-1", true, true, {QStringLiteral("project-a")}};
                peer.supportedOptionalCapabilities = QSet<QString>(supported.begin(), supported.end());
                return peer;
            }, 7, &server);
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(session && session->welcome(), 5000);
    QCOMPARE(session->welcome()->negotiatedCapabilities,
        QSet<QString>(expected.begin(), expected.end()));
    session->revoke();
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
}

void TestForwardHostCapabilities::ingressOnlyNegotiatesAnchorsWithAnInstalledPersister_data()
{
    QTest::addColumn<bool>("installPersister");
    QTest::addColumn<bool>("explicitlyRequestAnchor");
    QTest::newRow("no-persister-no-anchor") << false << false;
    QTest::newRow("host-setting-cannot-pretend-to-install-a-persister") << false << true;
    QTest::newRow("installed-persister-enables-anchor") << true << false;
    QTest::newRow("installed-and-explicit") << true << true;
}

void TestForwardHostCapabilities::ingressOnlyNegotiatesAnchorsWithAnInstalledPersister()
{
    QFETCH(bool, installPersister);
    QFETCH(bool, explicitlyRequestAnchor);
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    if (explicitlyRequestAnchor) QVERIFY(ingress.setSupportedOptionalCapabilities({"alarmRecoveryAnchorV1"}));
    if (installPersister) QVERIFY(ingress.setAlarmAnchorPersister(
        [&](const auto &, const auto &) { ++writes; return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    const auto welcome = *ingress.activeSession(u"node-1")->welcome();
    QCOMPARE(welcome.negotiatedCapabilities.contains("alarmRecoveryAnchorV1"), installPersister);
    QVERIFY(!welcome.negotiatedCapabilities.contains("controlSimulationV1"));
    QVERIFY(!welcome.negotiatedCapabilities.contains("iec61850DataV1"));
    QVERIFY(!welcome.negotiatedCapabilities.contains("iec61850ResourcesV1"));
    const auto snapshot = snapshotFrames();
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    const auto pointAck = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(pointAck.value("messageType"), QJsonValue("DataAck"));
    QCOMPARE(pointAck.value("nextSequence"), QJsonValue("5"));
    client.write(frame(bytes(fw::AlarmRecoveryAnchorCodec::json(anchor(welcome.sessionEpoch, snapshot.digest)))));
    if (installPersister) {
        const auto acknowledgement = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
        QCOMPARE(acknowledgement.value("messageType"), QJsonValue("AlarmRecoveryAnchorAck"));
        QCOMPARE(acknowledgement.value("status"), QJsonValue("locallyPersisted"));
        QCOMPARE(writes.load(), 1);
        QVERIFY(ingress.activeSession(u"node-1"));
    } else {
        QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
        QCOMPARE(writes.load(), 0);
    }
    ingress.stop();
}

void TestForwardHostCapabilities::recoveryDisplayUpdatesNeverEnterBusinessConsumers_data()
{
    QTest::addColumn<QString>("ending");
    QTest::newRow("disconnect-without-checkpoint") << QStringLiteral("disconnect");
    QTest::newRow("publication-stops-display") << QStringLiteral("quiesce");
    QTest::newRow("incomplete-business-snapshot") << QStringLiteral("stall");
}

void TestForwardHostCapabilities::recoveryDisplayUpdatesNeverEnterBusinessConsumers()
{
    QFETCH(QString, ending);
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    QVERIFY(ingress.setSupportedOptionalCapabilities({"recoveryPointDisplayV1"}));
    QVERIFY(ingress.setAlarmAnchorPersister([&](const auto &, const auto &) { ++writes; return false; }));
    QVERIFY(ingress.setRecoveryObservationPersister([&](const auto &) {
        ++writes;
        return app::RecoveryObservationInputResult{};
    }));
    QVERIFY(ingress.setObservationBoundaryPersister([&](const auto &) {
        ++writes;
        return persistence::DbResult<bool>::success(false);
    }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
                           &error, bindingsLoader()), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto offer = QJsonDocument::fromJson(hello()).object();
    auto caps = offer["capabilities"].toArray();
    for (const auto *name : {"publicationQuiesceV1", "recoveryObservationsV1", "recoveryObservationTransportV2",
                             "recoveryObservationBoundariesV1", "recoveryPointDisplayV1"})
        caps.append(name);
    offer["capabilities"] = caps;
    client.write(frame(bytes(offer)));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    QVERIFY(ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities.contains("recoveryPointDisplayV1"));

    int business = 0, deltas = 0, stateChanges = 0;
    const auto countBusiness = [&] { ++business; };
    connect(&ingress, &app::ForwardIngress::alarmBoundaryAccepted, this, countBusiness);
    connect(&ingress, &app::ForwardIngress::alarmBatchAccepted, this, countBusiness);
    connect(&ingress, &app::ForwardIngress::pointValuesChanged, this, countBusiness);
    connect(&ingress, &app::ForwardIngress::pointBatchAccepted, this, countBusiness);
    connect(&ingress, &app::ForwardIngress::pointDisplayValuesChanged, this, [&] { ++deltas; });
    connect(&ingress, &app::ForwardIngress::pointStateChanged, this, [&] { ++stateChanges; });
    QSignalSpy partitions(&ingress, &app::ForwardIngress::pointPartitionChanged);
    auto snapshot = snapshotFrames();
    auto begin = QJsonDocument::fromJson(snapshot.payloads.first()).object();
    begin["recoveryDisplayOnly"] = true;
    snapshot.payloads.first() = bytes(begin);
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    const auto ack = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(ack["level"].toString(), QStringLiteral("received"));
    QCOMPARE(ack["nextSequence"].toString(), QStringLiteral("5"));
    QCOMPARE(stateChanges, 1);
    auto batch = QJsonDocument::fromJson(snapshot.payloads.at(1)).object();
    auto value = batch.take("points").toArray().first().toObject();
    batch.remove("chunkIndex");
    batch.remove("snapshotId");
    batch["messageType"] = "PointUpdateBatch";
    value["sequence"] = "5";
    value["receivedTime"] = QJsonObject{{"seconds", "102"}, {"nanos", 0}};
    batch["updates"] = QJsonArray{value};
    client.write(frame(bytes(batch)));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()["nextSequence"].toString(),
             QStringLiteral("6"));
    const auto display = ingress.displayPointView(u"node-1", u"project-a");
    QVERIFY(display && display.availability() == realtime::PartitionAvailability::Current);
    QCOMPARE(display.nextSequence(), quint64(6));
    const auto primary = ingress.pointView(u"node-1", u"project-a");
    QVERIFY(!primary || primary.availability() != realtime::PartitionAvailability::Current);
    QCOMPARE(deltas, 1);
    QCOMPARE(stateChanges, 1);
    QCOMPARE(business, 0);
    QCOMPARE(writes.load(), 0);
    QCOMPARE(partitions.size(), 1);
    const auto session = ingress.activeSession(u"node-1");
    const QPointer<QTimer> deadline = session->findChild<QTimer *>(QStringLiteral("recoveryDisplayTransferDeadline"));
    QVERIFY(deadline && !deadline->isActive());
    QCOMPARE(deadline->interval(), 10000);
    if (ending == u"quiesce") {
        QVERIFY(session->requestPublicationQuiesce(u"project-a", u"publication-1"));
        auto request = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
        QCOMPARE(request["messageType"].toString(), QStringLiteral("PublicationQuiesce"));
        request["messageType"] = "PublicationQuiesceAck";
        client.write(frame(bytes(request)));
        QTRY_VERIFY(ingress.activeSession(u"node-1")
                    && session->publicationQuiescedFor(u"project-a", u"publication-1"));
        QCOMPARE(client.state(), QAbstractSocket::ConnectedState);
    } else {
        if (ending == u"stall") {
            begin.remove("recoveryDisplayOnly");
            begin["streamId"] = "business-stream";
            begin["snapshotId"] = "business-snapshot";
            client.write(frame(bytes(begin)));
            QTRY_VERIFY(deadline && deadline->isActive());
            QCOMPARE(ingress.displayPointView(u"node-1", u"project-a").nextSequence(), quint64(6));
            deadline->start(1);
        } else client.disconnectFromHost();
        QTRY_VERIFY(!ingress.activeSession(u"node-1"));
    }
    QCOMPARE(partitions.size(), 2);
    QCOMPARE(business, 0);
    const auto disconnected = ingress.displayPointView(u"node-1", u"project-a");
    QVERIFY(!disconnected || disconnected.availability() != realtime::PartitionAvailability::Current);
    ingress.stop();
}

void TestForwardHostCapabilities::ingressCoverageConsumerOwnsPrecommitAdmission_data()
{
    QTest::addColumn<int>("mode");QTest::newRow("no-consumer-no-capability")<<0;
    QTest::newRow("accepted")<<1;QTest::newRow("rejected")<<2;QTest::newRow("throws")<<3;
}
void TestForwardHostCapabilities::ingressCoverageConsumerOwnsPrecommitAdmission()
{
    QFETCH(int,mode);app::ForwardIngress ingress;int calls=0;bool preceding=false;
    QVERIFY(ingress.setSupportedOptionalCapabilities({"pointDependencyIsolationV1"}));
    if(mode)QVERIFY(ingress.setPointEvidenceConsumer([&](const auto &batch,const auto &before){
        ++calls;const auto visible=ingress.pointView(u"node-1",u"project-a");
        preceding=before.nextSequence()==5&&visible.nextSequence()==5&&visible.pointCount()==0
            &&batch.changes.size()==1&&batch.changes[0].kind==realtime::PointEvidenceKind::Baseline;
        if(mode==3)throw std::runtime_error("injected consumer failure");
        return mode==1;
    }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,
        [](QStringView,QStringView,QStringView,QString *)->std::optional<QHash<QString,fw::TrustedSnapshotBinding>>{
            return QHash<QString,fw::TrustedSnapshotBinding>{{"point-1",{"binding-1","channel-1","iec104","doublePoint",3}}};
        }),qPrintable(error));
    QVERIFY(!ingress.setPointEvidenceConsumer({}));
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    auto greeting=QJsonDocument::fromJson(hello(false,true)).object();auto caps=greeting["capabilities"].toArray();
    caps.append("pointDependencyIsolationV1");greeting["capabilities"]=caps;client.write(frame(bytes(greeting)));
    QByteArray received;QVERIFY(!takeFrame(&client,&received).isEmpty());
    QTRY_VERIFY(ingress.activeSession(u"node-1"));
    QCOMPARE(ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities.contains("pointDependencyIsolationV1"),mode!=0);
    if(!mode){QCOMPARE(calls,0);ingress.stop();return;}
    auto frames=snapshotFrames(true).payloads;
    auto chunk=QJsonDocument::fromJson(frames[1]).object();const auto observation=chunk["points"].toArray()[0].toObject();
    chunk["schemaVersion"]=3;chunk["points"]=QJsonArray{QJsonObject{{"pointId","point-1"},{"bindingId","binding-1"},
        {"channelId","channel-1"},{"availability","missingFirstValue"}}};frames[1]=bytes(chunk);
    QByteArray length(8,'\0');qToBigEndian<quint64>(quint64(frames[1].size()),length.data());
    QCryptographicHash hash(QCryptographicHash::Sha256);hash.addData(length);hash.addData(frames[1]);
    const auto catalog=PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-a",u"revision-3",u"node-1",
        {{"point-1","binding-1","channel-1","iec104","doublePoint",3}});
    for(const auto index:{0,3}){auto boundary=QJsonDocument::fromJson(frames[index]).object();
        boundary["schemaVersion"]=3;boundary["catalogSha256"]=QString::fromLatin1(catalog.toHex());
        if(index==3)boundary["chunksSha256"]=QString::fromLatin1(hash.result().toHex());frames[index]=bytes(boundary);}
    for(const auto &payload:frames)client.write(frame(payload));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object()["nextSequence"],QJsonValue("5"));
    auto batch=QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","PointDependencyEvidenceBatch"},
        {"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-3"},
        {"streamId","point-stream-1"},{"catalogSha256",QString::fromLatin1(catalog.toHex())},
        {"changes",QJsonArray{QJsonObject{{"sequence","5"},{"kind","baseline"},{"scopeId","point-1"},{"observation",observation}}}}};
    client.write(frame(bytes(batch)));
    if(mode==1){
        QCOMPARE(QJsonDocument::fromJson(takeFrame(&client,&received)).object()["nextSequence"],QJsonValue("6"));
        QVERIFY(ingress.pointView(u"node-1",u"project-a").evidence(u"point-1")->available());
    }else{
        QTRY_COMPARE_WITH_TIMEOUT(client.state(),QAbstractSocket::UnconnectedState,5000);
        received+=client.readAll();QVERIFY(!received.contains("DataAck"));
    }
    QCOMPARE(calls,1);QVERIFY(preceding);ingress.stop();QVERIFY(ingress.setPointEvidenceConsumer({}));
}

void TestForwardHostCapabilities::ingressRejectsUnnegotiatedAnchorBeforeCallingPersister()
{
    std::atomic_int writes{0};
    app::ForwardIngress ingress;
    QVERIFY(ingress.setAlarmAnchorPersister([&](const auto &, const auto &) { ++writes; return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Unknown);
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello(false)));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Connected);
    const auto welcome = *ingress.activeSession(u"node-1")->welcome();
    QVERIFY(!welcome.negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    const auto snapshot = snapshotFrames();
    for (const auto &payload : snapshot.payloads) client.write(frame(payload));
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    client.write(frame(bytes(fw::AlarmRecoveryAnchorCodec::json(anchor(welcome.sessionEpoch, snapshot.digest)))));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QAbstractSocket::UnconnectedState, 5000);
    QCOMPARE(writes.load(), 0);
    QVERIFY(!ingress.activeSession(u"node-1"));
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Disconnected);
    QCOMPARE(ingress.nodeConnection(u"node-1").sessionEpoch, welcome.sessionEpoch);
    QCOMPARE(ingress.nodeConnection(u"node-1").disconnectReason, fw::ForwardSessionCloseReason::ProtocolRejected);
    ingress.stop();
    QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Unknown);
}

void TestForwardHostCapabilities::ingressPreservesLocalCloseReasons()
{
    using Reason = fw::ForwardSessionCloseReason;
    app::ForwardIngress ingress;
    QVector<app::ForwardNodeConnectionObservation> observed;
    QVERIFY(ingress.setConnectionObserver([&](const QString &project,const QString &revision,const QString &node,const app::ForwardNodeConnectionObservation &o) {
        QCOMPARE(project,QString("project-a"));QCOMPARE(revision,QString("revision-3"));QCOMPARE(node,QString("node-1"));observed.push_back(o);
    }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QVERIFY(!ingress.setConnectionObserver({}));
    quint64 lastEpoch = 0;
    for (const auto reason : {Reason::TransportDisconnected, Reason::ConfigurationChanged,
             Reason::CenterProcessingFailed, Reason::CenterRevoked, Reason::ServiceStopped}) {
        QSslSocket client;
        client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
        client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
        client.write(frame(hello(false)));
        QByteArray received;
        QVERIFY(!takeFrame(&client, &received).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
        auto session = ingress.activeSession(u"node-1");
        const auto epoch = session->welcome()->sessionEpoch;
        QVERIFY(epoch > lastEpoch);
        lastEpoch = epoch;
        QVERIFY(!ingress.nodeConnection(u"node-1").json().contains("disconnectReason"));
        Reason captured = Reason::None;
        connect(session, &fw::ForwardTlsSession::closed, this, [session, &captured] {
            captured = session->closeReason();
            session->revoke();
            QCOMPARE(session->closeReason(), captured);
        });
        if (reason == Reason::TransportDisconnected) client.abort();
        else if (reason == Reason::ServiceStopped) ingress.stop();
        else session->revoke(reason);
        QTRY_COMPARE_WITH_TIMEOUT(captured, reason, 5000);
        QVERIFY(observed.size()>=2);
        QCOMPARE(observed[observed.size()-2].status,app::ForwardNodeConnectionObservation::Status::Connected);
        QCOMPARE(observed.back().status,app::ForwardNodeConnectionObservation::Status::Disconnected);
        QCOMPARE(observed.back().disconnectReason,reason);
        QCOMPARE(observed.back().sessionEpoch,epoch);
        if (reason == Reason::ServiceStopped)
            QCOMPARE(ingress.nodeConnection(u"node-1").status, app::ForwardNodeConnectionObservation::Status::Unknown);
        else {
            QCOMPARE(ingress.nodeConnection(u"node-1").sessionEpoch, epoch);
            QCOMPARE(ingress.nodeConnection(u"node-1").disconnectReason, reason);
        }
    }
}

void TestForwardHostCapabilities::ingressReplacementKeepsNewConnectionEvidence()
{
    app::ForwardIngress ingress;
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}},
        &error, bindingsLoader()), qPrintable(error));
    QSslSocket first, second;
    for (auto *client : {&first, &second})
        client->setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    first.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(first.isEncrypted(), 5000);
    first.write(frame(hello(false)));
    QByteArray received;
    QVERIFY(!takeFrame(&first, &received).isEmpty());
    auto previous = ingress.activeSession(u"node-1");
    QVERIFY(previous);
    const auto oldEpoch = previous->welcome()->sessionEpoch;
    fw::ForwardSessionCloseReason reason = fw::ForwardSessionCloseReason::None;
    connect(previous, &fw::ForwardTlsSession::closed, this, [previous, &reason] {
        reason = previous->closeReason();
    });
    second.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(second.isEncrypted(), 5000);
    second.write(frame(hello(false)));
    received.clear();
    QVERIFY(!takeFrame(&second, &received).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(reason, fw::ForwardSessionCloseReason::SessionReplaced, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(first.state(), QAbstractSocket::UnconnectedState, 5000);
    const auto current = ingress.nodeConnection(u"node-1");
    QVERIFY(current.sessionEpoch > oldEpoch);
    QCOMPARE(current.status, app::ForwardNodeConnectionObservation::Status::Connected);
    QVERIFY(!current.json().contains("disconnectReason"));
    ingress.stop();
}

void TestForwardHostCapabilities::ingressCompactSnapshotWorksWithoutPartitionRuntime_data()
{
    QTest::addColumn<bool>("enabled");
    QTest::newRow("negotiated") << true;
    QTest::newRow("not-negotiated") << false;
}

void TestForwardHostCapabilities::ingressCompactSnapshotWorksWithoutPartitionRuntime()
{
    QFETCH(bool, enabled);
    app::ForwardIngress ingress;
    if(enabled)QVERIFY(ingress.setSupportedOptionalCapabilities({"pointSnapshotCompactV2"}));
    QString error;QVERIFY2(ingress.start(settings(m_directory.path()),{{"project-a","revision-3"}},&error,bindingsLoader()),qPrintable(error));
    QSslSocket client;client.setSslConfiguration(configuration(m_directory.path(),"client",{cert(m_directory.path(),"localhost")}));
    client.connectToHostEncrypted("127.0.0.1",ingress.listeningPort(),"localhost");QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(),5000);
    client.write(frame(hello(false,true)));QByteArray received;QVERIFY(!takeFrame(&client,&received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"),5000);
    QCOMPARE(ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities.contains("pointSnapshotCompactV2"),enabled);
    const auto snapshot=snapshotFrames(true);
    for(const auto &payload:snapshot.payloads)client.write(frame(payload));
    if(enabled){const auto ack=QJsonDocument::fromJson(takeFrame(&client,&received)).object();
        QCOMPARE(ack["messageType"].toString(),QStringLiteral("DataAck"));QCOMPARE(ack["nextSequence"].toString(),QStringLiteral("5"));
        QVERIFY(ingress.activeSession(u"node-1"));}
    else QTRY_COMPARE_WITH_TIMEOUT(client.state(),QAbstractSocket::UnconnectedState,5000);
    ingress.stop();
}

void TestForwardHostCapabilities::ingressSupportCanOnlyChangeWhileStopped()
{
    app::ForwardIngress ingress;
    QVERIFY(!ingress.setSupportedOptionalCapabilities({"unknownOptionalV1"}));
    QVERIFY(!ingress.setSupportedOptionalCapabilities({"runtimeBundleV1"}));
    QVERIFY(!ingress.setSupportedOptionalCapabilities({"partitionedPointStreamV1"}));
    QVERIFY(ingress.setSupportedOptionalCapabilities({"pointSnapshotCompactV2"}));
    QVERIFY(ingress.setSupportedOptionalCapabilities({"controlSimulationV1"}));
    QVERIFY(ingress.setAlarmAnchorPersister([](const auto &, const auto &) { return true; }));
    QString error;
    QVERIFY2(ingress.start(settings(m_directory.path()), {}, &error), qPrintable(error));
    QVERIFY(!ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(!ingress.setAlarmAnchorPersister({}));
    ingress.stop();
    QVERIFY(ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(ingress.setAlarmAnchorPersister({}));
    QVERIFY2(ingress.start(settings(m_directory.path()), {}, &error), qPrintable(error));
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    client.write(frame(hello()));
    QByteArray received;
    QVERIFY(!takeFrame(&client, &received).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    QCOMPARE(ingress.activeSession(u"node-1")->welcome()->negotiatedCapabilities,
        QSet<QString>{"capabilityNegotiationV1"});
    ingress.stop();
}

void TestForwardHostCapabilities::ingressRejectsCrossThreadSupportChanges()
{
    app::ForwardIngress ingress;
    bool optionalAccepted = true;
    bool persisterAccepted = true;
    bool evidenceAccepted = true;
    std::thread other([&] {
        optionalAccepted = ingress.setSupportedOptionalCapabilities({"controlSimulationV1"});
        persisterAccepted = ingress.setAlarmAnchorPersister([](const auto &, const auto &) { return true; });
        evidenceAccepted = ingress.setPointEvidenceConsumer([](const auto &, const auto &) { return true; });
    });
    other.join();
    QVERIFY(!optionalAccepted);
    QVERIFY(!persisterAccepted);
    QVERIFY(!evidenceAccepted);
    QVERIFY(ingress.setSupportedOptionalCapabilities({}));
    QVERIFY(ingress.setAlarmAnchorPersister({}));
}

void TestForwardHostCapabilities::isolatedNodeTrustRejectsRevocationDuringBackgroundRead()
{
    app::ForwardIngress ingress;
    QVERIFY(ingress.enableIsolatedPartitionTransportForTests());
    auto authority=std::make_shared<PartitionAuthorityFixture>();
    auto fixture=std::make_shared<NodeTrustFixture>();
    fixture->credential.nodeId=QStringLiteral("node-1");
    fixture->credential.machineIdentityId=QStringLiteral("machine-1");
    fixture->credential.certificateSha256=QString(64,u'a');
    fixture->credential.enabled=true;fixture->credential.managed=true;
    fixture->credential.rowVersion=1;fixture->credential.authzVersion=1;
    fixture->credential.grants={{QStringLiteral("project-a"),true,1}};
    QSignalSpy loaded(&ingress,&app::ForwardIngress::isolatedNodeTrustLoadedForTests);
    const auto guard=partitionAuthority(authority)(u"project-a",u"node-1",u"revision-3");
    QVERIFY(ingress.loadIsolatedNodeTrustForTests([fixture] {return std::make_unique<NodeTrustRepository>(fixture);},
        QStringLiteral("project-a"),QStringLiteral("node-1"),QStringLiteral("revision-3"),guard));
    QTRY_VERIFY_WITH_TIMEOUT(fixture->entered.load(),5000);
    authority->invalidate();authority->renew();fixture->release.release();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);
    QVERIFY(!loaded.takeFirst().first().toBool());
    ingress.stop();
}

// This exercises the real center TLS session and its bounded worker handoff.
// The committed plan is a test fixture; it does not exercise SQL publication.
void TestForwardHostCapabilities::isolatedPartitionTlsAppliesAndResynchronizesIndependently()
{
    using namespace PowerComm::ForwardWire;
    app::ForwardIngress ingress;
    auto authority=std::make_shared<PartitionAuthorityFixture>();
    QVERIFY(ingress.enableIsolatedPartitionTransportForTests());
    using NodeRepo = persistence::mysql::MySqlForwardNodeTrustRepository;
    std::unique_ptr<NodeRepo> nodeRepo;
    std::unique_ptr<identity::ForwardNodeTrustService> nodeService;
    identity::ForwardNodeMutation nodeMutation;
    const auto mysqlPort=qEnvironmentVariableIntValue("POWERCOMMSCADA_NODE_TRUST_MYSQL_PORT");
    if(mysqlPort) {
        persistence::mysql::MySqlProbeConfig config;
        config.host=QStringLiteral("127.0.0.1");config.port=quint16(mysqlPort);config.username=QStringLiteral("root");
        config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_NODE_TRUST_MYSQL_DATABASE");
        QVERIFY(config.databaseName.startsWith(u"powercommscada_node_trust_"));
        const auto migrations=persistence::mysql::loadMySqlMigrations();QVERIFY(migrations);
        persistence::mysql::MySqlMigrationOptions options;options.connection=config;options.actor=QStringLiteral("node-trust-test");options.backupConfirmed=true;
        const auto applied=persistence::mysql::MySqlMigrationRunner::apply(options,{},migrations.value());
        QVERIFY2(applied,applied ? "" : qPrintable(applied.error().diagnosticCode));
        {
            auto db=QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"),QStringLiteral("node-trust-project-fixture"));
            db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
            QVERIFY(db.open(config.username,{}));QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at) VALUES('project-a','Node test','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))")));
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("node-trust-project-fixture"));
        auto connected=NodeRepo::connect(config,{});QVERIFY(connected);nodeRepo=connected.takeValue();
        nodeService=std::make_unique<identity::ForwardNodeTrustService>(*nodeRepo,[authority] {
            authority->invalidate();return std::static_pointer_cast<void>(std::make_shared<int>(1));
        },[]{return true;});
        nodeMutation.actorId=QStringLiteral("tester");nodeMutation.desired.nodeId=QStringLiteral("node-1");
        nodeMutation.desired.machineIdentityId=QStringLiteral("machine-1");
        nodeMutation.desired.certificateSha256=QString::fromLatin1(settings(m_directory.path()).registrations.first().certificateSha256);
        nodeMutation.desired.grants={{QStringLiteral("project-a"),true,0}};
        QVERIFY(nodeService->replace(nodeMutation));nodeMutation.expectedRowVersion=1;
        nodeMutation.desired.enabled=true;nodeMutation.desired.managed=true;QVERIFY(nodeService->replace(nodeMutation));
        nodeMutation.expectedRowVersion=2;authority->renew();
        const auto guard=partitionAuthority(authority)(u"project-a",u"node-1",u"revision-3");
        QSignalSpy loaded(&ingress,&app::ForwardIngress::isolatedNodeTrustLoadedForTests);
        QVERIFY(ingress.loadIsolatedNodeTrustForTests([config] {
            auto repository=NodeRepo::connect(config,{});
            return repository ? std::unique_ptr<identity::IForwardNodeTrustRepository>(repository.takeValue()) : nullptr;
        },QStringLiteral("project-a"),QStringLiteral("node-1"),QStringLiteral("revision-3"),guard));
        QTRY_COMPARE_WITH_TIMEOUT(loaded.size(),1,5000);QVERIFY(loaded.takeFirst().first().toBool());
    } else QVERIFY(ingress.setIsolatedPartitionAuthorityGuardForTests(partitionAuthority(authority)));
    bool revokeBeforeAck=false,ackHookFired=false;
    connect(&ingress,&app::ForwardIngress::isolatedPartitionAckReadyForTests,&ingress,[&] {
        if(revokeBeforeAck){
            if(nodeService){nodeMutation.desired.enabled=false;QVERIFY(nodeService->replace(nodeMutation));}
            else authority->invalidate();
            authority->renew();ackHookFired=true;
        }
    });
    const QHash<QString, fw::TrustedSnapshotBinding> bindings{
        {"point-1", {"binding-1", "channel-1", "iec104", "doublePoint"}},
        {"point-2", {"binding-2", "channel-2", "iec104", "doublePoint"}}};
    QString error;
    if(mysqlPort) {
        auto wrong=settings(m_directory.path());wrong.registrations[0].machineIdentityId=QStringLiteral("other-machine");
        QVERIFY(!ingress.start(wrong, {{"project-a", "revision-3"}}, &error, bindingsLoader()));
        wrong=settings(m_directory.path());wrong.registrations[0].certificateSha256=QByteArray(64,'a');
        QVERIFY(!ingress.start(wrong, {{"project-a", "revision-3"}}, &error, bindingsLoader()));
    }
    QVERIFY2(ingress.start(settings(m_directory.path()), {{"project-a", "revision-3"}}, &error,
        [bindings](QStringView, QStringView, QStringView, QString *)
            -> std::optional<QHash<QString, fw::TrustedSnapshotBinding>> { return bindings; }), qPrintable(error));
    const auto plan = buildRuntimePartitionPlan("project-a", "revision-3", "node-1", 1,
        {{"point-1", "binding-1", "channel-1"}, {"point-2", "binding-2", "channel-2"}},
        nullptr, nullptr, RuntimePartitionLimits::PointsPerPartition);
    QVERIFY(plan);
    RuntimeBundleManifest manifest;
    manifest.projectId = "project-a"; manifest.nodeId = "node-1"; manifest.revisionId = "revision-3";
    manifest.sourceRowVersion = 1; manifest.planSha256 = runtimePartitionPlanDigest(*plan);
    for (const auto &part : plan->partitions) {
        manifest.partitions.append({part.partitionId, part.channelId, 1});
        manifest.blocks.append({part.partitionId, QByteArray(64, 'a'), 1, 1});
    }
    const auto encodedManifest = encodeRuntimeBundleManifest(manifest);
    QVERIFY(!encodedManifest.isEmpty());
    project::PublicationTask task;
    task.publicationId = "publication-1"; task.projectId = "project-a"; task.nodeId = "node-1";
    task.revisionId = "revision-3"; task.initiatedBy = "tester"; task.sourceRowVersion = 1;
    task.artifactRowVersion = 1; task.artifactFormat = "bundle_v1";
    task.modelSha256 = QCryptographicHash::hash(encodedManifest, QCryptographicHash::Sha256).toHex();
    task.status = project::PublicationTaskStatus::Completed;
    task.createdAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    task.updatedAtUtc = QDateTime::currentDateTimeUtc();
    QVERIFY(!ingress.adoptCommittedSingleNode(task)); // legacy path must never open a bundle scope
    auto store = std::make_shared<realtime::PartitionedPointStore>(*plan);
    auto legacyTask=task;legacyTask.artifactFormat=QStringLiteral("legacy");
    QVERIFY(!ingress.installCommittedPartitionStore(legacyTask,manifest,store));
    QVERIFY(ingress.installIsolatedPartitionRouteForTests(task, manifest, *plan, bindings, store, 1));

    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    client.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    auto greeting = QJsonDocument::fromJson(hello(false)).object();
    auto capabilities = greeting["capabilities"].toArray(); capabilities.append("partitionedPointStreamV1");
    greeting["capabilities"] = capabilities;
    client.write(frame(bytes(greeting)));
    QByteArray received;
    const auto welcome = QJsonDocument::fromJson(takeFrame(&client, &received)).object();
    QCOMPARE(welcome["messageType"], QJsonValue("ForwardWelcome"));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    const auto epoch = ingress.activeSession(u"node-1")->welcome()->sessionEpoch;

    auto partitionFor = [&](int number) {
        for (const auto &part : plan->partitions)
            if (part.channelId == QString("channel-%1").arg(number)) return part.partitionId;
        return QString{};
    };
    for (int number = 1; number <= 2; ++number) {
        const auto partition = partitionFor(number);
        const auto cursor = store->cursor(partition);
        QVERIFY(cursor);
        auto original = snapshotFrames();
        QList<QJsonObject> objects;
        for (const auto &payload : original.payloads) {
            auto object = QJsonDocument::fromJson(payload).object();
            object["streamId"] = QString("stream-%1").arg(number);
            object["snapshotId"] = QString("snapshot-%1").arg(number);
            objects.append(object);
        }
        auto chunk = objects[1]; auto point = chunk["points"].toArray().first().toObject();
        point["pointId"] = QString("point-%1").arg(number);
        point["bindingId"] = QString("binding-%1").arg(number);
        point["channelId"] = QString("channel-%1").arg(number);
        chunk["points"] = QJsonArray{point}; objects[1] = chunk;
        auto cursorObject = objects[2]; cursorObject["sourceGenerations"] = QJsonArray{
            QJsonObject{{"bindingId", QString("binding-%1").arg(number)}, {"generation", "1"}}};
        objects[2] = cursorObject;
        const auto chunkBytes = bytes(objects[1]); char prefix[8];
        qToBigEndian<quint64>(quint64(chunkBytes.size()), reinterpret_cast<uchar *>(prefix));
        QCryptographicHash digest(QCryptographicHash::Sha256);
        digest.addData(QByteArrayView(prefix, 8)); digest.addData(chunkBytes);
        objects[3]["chunksSha256"] = QString::fromLatin1(digest.result().toHex());
        const auto kinds = {PartitionDataKind::SnapshotBegin, PartitionDataKind::SnapshotChunk,
                            PartitionDataKind::SnapshotCursor, PartitionDataKind::SnapshotEnd};
        int index = 0;
        for (const auto kind : kinds) {
            PartitionDataFrame message;
            message.identity = {"project-a", "revision-3", "node-1", "instance-1", partition,
                                cursor->planSha256, epoch, cursor->incarnation};
            message.kind = kind; message.sequence = 5; message.payload = bytes(objects[index++]);
            const auto payload = encodePartitionDataFrame(message); QVERIFY(!payload.isEmpty());
            client.write(frame(payload));
        }
        auto snapshotAck = decodePartitionDataFrame(takeFrame(&client, &received));
        QVERIFY(snapshotAck); QCOMPARE(snapshotAck->kind, PartitionDataKind::SnapshotAck);
        QCOMPARE(store->status().current, number - 1);
        PartitionDataFrame barrier;
        barrier.identity = snapshotAck->identity; barrier.kind = PartitionDataKind::SyncBarrier;
        barrier.sequence = 5; barrier.streamId = QString("stream-%1").arg(number);
        barrier.snapshotId = QString("snapshot-%1").arg(number);
        client.write(frame(encodePartitionDataFrame(barrier)));
        auto barrierAck = decodePartitionDataFrame(takeFrame(&client, &received));
        QVERIFY(barrierAck); QCOMPARE(barrierAck->kind, PartitionDataKind::SyncBarrierAck);
        QCOMPARE(store->status().current, number);
    }
    const auto sendDelta = [&](int number, quint64 sequence) {
        const auto partition = partitionFor(number); const auto cursor = store->cursor(partition);
        if (!cursor) return;
        auto object = QJsonDocument::fromJson(snapshotFrames().payloads[1]).object();
        auto point = object["points"].toArray().first().toObject();
        point["pointId"] = QString("point-%1").arg(number); point["bindingId"] = QString("binding-%1").arg(number);
        point["channelId"] = QString("channel-%1").arg(number); point["sequence"] = QString::number(sequence);
        object.remove("points"); object.remove("chunkIndex"); object.remove("snapshotId");
        object["messageType"] = "PointUpdateBatch"; object["streamId"] = QString("stream-%1").arg(number);
        object["updates"] = QJsonArray{point};
        PartitionDataFrame message;
        message.identity = {"project-a", "revision-3", "node-1", "instance-1", partition,
                            cursor->planSha256, epoch, cursor->incarnation};
        message.kind = PartitionDataKind::Delta; message.sequence = sequence; message.payload = bytes(object);
        client.write(frame(encodePartitionDataFrame(message)));
    };
    sendDelta(1, 7);
    auto resync = decodePartitionDataFrame(takeFrame(&client, &received));
    QVERIFY(resync); QCOMPARE(resync->kind, PartitionDataKind::ResyncAck);
    QCOMPARE(store->status().stale, 1); QCOMPARE(store->status().current, 1);
    sendDelta(2, 5);
    auto deltaAck = decodePartitionDataFrame(takeFrame(&client, &received));
    QVERIFY(deltaAck); QCOMPARE(deltaAck->kind, PartitionDataKind::DeltaAck);
    QCOMPARE(store->status().current, 1);
    client.disconnectFromHost();
    QTRY_COMPARE_WITH_TIMEOUT(store->status().current, 0, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"), 5000);
    // Give the bounded worker handoff time to retire the old session before
    // reconnecting; stale values must never become current merely on login.
    QTest::qWait(100);
    QSslSocket reconnected;
    reconnected.setSslConfiguration(configuration(m_directory.path(), "client", {cert(m_directory.path(), "localhost")}));
    reconnected.connectToHostEncrypted("127.0.0.1", ingress.listeningPort(), "localhost");
    QTRY_VERIFY_WITH_TIMEOUT(reconnected.isEncrypted(), 5000);
    reconnected.write(frame(bytes(greeting)));
    QByteArray secondBuffer;
    const auto secondWelcome = QJsonDocument::fromJson(takeFrame(&reconnected, &secondBuffer)).object();
    QCOMPARE(secondWelcome["messageType"], QJsonValue("ForwardWelcome"));
    QTRY_VERIFY_WITH_TIMEOUT(ingress.activeSession(u"node-1"), 5000);
    const auto newEpoch = ingress.activeSession(u"node-1")->welcome()->sessionEpoch;
    QVERIFY(newEpoch > epoch);
    QTRY_VERIFY_WITH_TIMEOUT(store->cursor(partitionFor(2)).has_value(), 5000);
    QCOMPARE(store->cursor(partitionFor(2))->sessionEpoch, newEpoch);
    QCOMPARE(store->status().current, 0);
    // Reopening the directory does not revive the guard captured by the old
    // route. A pending reply is not sent and the entire node is fenced.
    const auto newCursor=*store->cursor(partitionFor(2));
    PartitionDataFrame request;
    request.identity={"project-a","revision-3","node-1","instance-1",newCursor.partitionId,
                      newCursor.planSha256,newEpoch,newCursor.incarnation};
    request.kind=PartitionDataKind::Resync;request.sequence=1;
    revokeBeforeAck=true;
    reconnected.write(frame(encodePartitionDataFrame(request)));
    QTRY_VERIFY_WITH_TIMEOUT(ackHookFired,5000);
    QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"),5000);
    QTRY_COMPARE_WITH_TIMEOUT(reconnected.state(),QAbstractSocket::UnconnectedState,5000);
    QCOMPARE(reconnected.readAll(),QByteArray{});
    QCOMPARE(store->status().current,0);
    ingress.stop();
}

QTEST_GUILESS_MAIN(TestForwardHostCapabilities)
#include "test_forward_host_capabilities.moc"
