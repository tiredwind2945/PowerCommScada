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

QTEST_GUILESS_MAIN(TestForwardSessionGuard)
#include "test_forward_session_guard.moc"
