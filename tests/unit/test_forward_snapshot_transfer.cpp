#include "powercommscada/integration/forward/PointSnapshotTransfer.h"
#include "powercommscada/integration/forward/PointSnapshotStaging.h"
#include "powercommscada/integration/forward/PointSnapshotInstaller.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {
QByteArray bytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject common(QString type)
{
    return {{QStringLiteral("protocolVersion"), QStringLiteral("1")},
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("messageType"), type},
            {QStringLiteral("projectId"), QStringLiteral("project-1")},
            {QStringLiteral("nodeId"), QStringLiteral("node-1")},
            {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
            {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
            {QStringLiteral("streamId"), QStringLiteral("stream-1")},
            {QStringLiteral("snapshotId"), QStringLiteral("snapshot-1")}};
}

QJsonObject boundary(QString type, int pointCount = 2, int chunkCount = 2)
{
    auto object = common(type);
    object.insert(QStringLiteral("pointCount"), pointCount);
    object.insert(QStringLiteral("chunkCount"), chunkCount);
    object.insert(QStringLiteral("nextSequence"), QStringLiteral("42"));
    return object;
}

QJsonObject point(QString pointId, QString bindingId, QString generation = QStringLiteral("3"))
{
    return {{QStringLiteral("pointId"), pointId},
            {QStringLiteral("bindingId"), bindingId},
            {QStringLiteral("channelId"), QStringLiteral("channel-1")},
            {QStringLiteral("sourceGeneration"), generation},
            {QStringLiteral("value"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("doublePoint")},
                                                   {QStringLiteral("value"), QStringLiteral("on")}}},
            {QStringLiteral("quality"), QJsonObject{{QStringLiteral("validity"), QStringLiteral("good")},
                                                     {QStringLiteral("freshness"), QStringLiteral("fresh")},
                                                     {QStringLiteral("test"), false},
                                                     {QStringLiteral("substituted"), false},
                                                     {QStringLiteral("raw"), QJsonValue::Null}}},
            {QStringLiteral("sourceTime"), QJsonValue::Null},
            {QStringLiteral("receivedTime"), QJsonObject{{QStringLiteral("seconds"), QStringLiteral("123" )},
                                                          {QStringLiteral("nanos"), 5}}}};
}

QJsonObject chunk(int index, QJsonArray points)
{
    auto object = common(QStringLiteral("PointSnapshotChunk"));
    object.insert(QStringLiteral("chunkIndex"), index);
    object.insert(QStringLiteral("points"), points);
    return object;
}

QByteArray digest(const QVector<QByteArray> &chunks)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const QByteArray &chunk : chunks) {
        const quint64 length = static_cast<quint64>(chunk.size());
        char prefix[8];
        for (int i = 0; i < 8; ++i)
            prefix[i] = static_cast<char>((length >> (56 - i * 8)) & 0xff);
        hash.addData(QByteArrayView(prefix, 8));
        hash.addData(QByteArrayView(chunk));
    }
    return hash.result().toHex();
}

QJsonObject end(const QByteArray &sha, int pointCount = 2, int chunkCount = 2)
{
    auto object = boundary(QStringLiteral("EndPointSnapshot"), pointCount, chunkCount);
    object.insert(QStringLiteral("chunksSha256"), QString::fromLatin1(sha));
    return object;
}

ForwardWelcome welcome()
{
    ForwardWelcome result;
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.sessionEpoch = 1;
    result.maxBatchBytes = 1024 * 1024;
    result.expectedConfigRevisions.insert(QStringLiteral("project-1"), QStringLiteral("revision-1"));
    return result;
}

PointSnapshotCursor cursor()
{
    PointSnapshotCursor result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                       QStringLiteral("stream-1")};
    result.snapshotId = QStringLiteral("snapshot-1");
    result.nextSequence = 42;
    result.sourceGenerations.insert(QStringLiteral("binding-1"), 3);
    result.sourceGenerations.insert(QStringLiteral("binding-2"), 3);
    return result;
}
}  // namespace

class TestForwardSnapshotTransfer : public QObject
{
    Q_OBJECT
private slots:
    void coverageRequiresFullDirectoryAndIndependentCapability();
    void completesOnlyAfterExactChunksAndCursor();
    void rejectsMissingDuplicateAndUnexpectedPoints();
    void rejectsDigestCursorAndContextMismatch();
    void rejectsMalformedAndOversizedMessages();
    void acceptsEmptySnapshot();
    void acceptsAdaptiveChunkSizeAndRejectsBindingConflict();
    void stagesWholeImageOnlyAfterVerification();
    void discardsStagingOnOwnershipAndSessionChange();
    void discardsStagingOnDigestFailure();
    void stagesEmptySnapshot();
    void installsOnlyWithCurrentSessionAndPublishedOwnership();
};

void TestForwardSnapshotTransfer::completesOnlyAfterExactChunksAndCursor()
{
    PointSnapshotVerifier verifier;
    QSet<QString> expected{QStringLiteral("point-1"), QStringLiteral("point-2")};
    QVERIFY(verifier.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"))),
                           welcome(), expected));
    QVERIFY(!verifier.isComplete());
    const QByteArray first = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                  QStringLiteral("binding-1"))}));
    const QByteArray second = bytes(chunk(1, {point(QStringLiteral("point-2"),
                                                   QStringLiteral("binding-2"))}));
    PointSnapshotChunk staging;
    QVERIFY(verifier.acceptChunk(first, &staging));
    QCOMPARE(staging.points.size(), 1);
    QCOMPARE(staging.points[0].pointId, QStringLiteral("point-1"));
    QVERIFY(!verifier.isComplete());
    QVERIFY(verifier.acceptChunk(second, &staging));
    QVERIFY(verifier.finish(bytes(end(digest({first, second}))), cursor()));
    QVERIFY(verifier.isComplete());
    QVERIFY(!verifier.acceptChunk(second, &staging));
}

void TestForwardSnapshotTransfer::rejectsMissingDuplicateAndUnexpectedPoints()
{
    const auto beginMessage = bytes(boundary(QStringLiteral("BeginPointSnapshot")));
    PointSnapshotVerifier verifier;
    PointSnapshotChunk staging;
    const QByteArray first = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                  QStringLiteral("binding-1"))}));
    QVERIFY(verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1"),
                                                    QStringLiteral("point-2")}));
    QVERIFY(!verifier.acceptChunk(bytes(chunk(1, {point(QStringLiteral("point-2"),
                                                        QStringLiteral("binding-2"))})), &staging));
    QVERIFY(!verifier.isComplete());
    QVERIFY(verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1"),
                                                    QStringLiteral("point-2")}));
    QVERIFY(verifier.acceptChunk(first, &staging));
    QVERIFY(!verifier.finish(bytes(end(digest({first}))), cursor()));
    QVERIFY(verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1"),
                                                    QStringLiteral("point-2")}));
    QVERIFY(verifier.acceptChunk(first, &staging));
    QVERIFY(!verifier.acceptChunk(bytes(chunk(1, {point(QStringLiteral("point-1"),
                                                        QStringLiteral("binding-2"))})), &staging));
    QVERIFY(verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1"),
                                                    QStringLiteral("point-2")}));
    QVERIFY(!verifier.acceptChunk(bytes(chunk(0, {point(QStringLiteral("point-3"),
                                                        QStringLiteral("binding-1"))})), &staging));
    QVERIFY(verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1"),
                                                    QStringLiteral("point-2")}));
    QVERIFY(!verifier.acceptChunk(bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                        QStringLiteral("binding-1")),
                                              point(QStringLiteral("point-1"),
                                                    QStringLiteral("binding-1"))})), &staging));
}

void TestForwardSnapshotTransfer::rejectsDigestCursorAndContextMismatch()
{
    PointSnapshotVerifier verifier;
    const auto beginMessage = bytes(boundary(QStringLiteral("BeginPointSnapshot")));
    const QByteArray first = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                  QStringLiteral("binding-1"))}));
    const QByteArray second = bytes(chunk(1, {point(QStringLiteral("point-2"),
                                                   QStringLiteral("binding-2"))}));
    PointSnapshotChunk staging;
    auto feed = [&] {
        QVERIFY(verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1"),
                                                        QStringLiteral("point-2")}));
        QVERIFY(verifier.acceptChunk(first, &staging));
        QVERIFY(verifier.acceptChunk(second, &staging));
    };
    feed();
    QVERIFY(!verifier.finish(bytes(end(QByteArray(64, '0'))), cursor()));
    feed();
    auto wrongCursor = cursor();
    wrongCursor.sourceGenerations[QStringLiteral("binding-2")] = 4;
    QVERIFY(!verifier.finish(bytes(end(digest({first, second}))), wrongCursor));
    auto wrongWelcome = welcome();
    wrongWelcome.expectedConfigRevisions[QStringLiteral("project-1")] = QStringLiteral("other");
    QVERIFY(!verifier.begin(beginMessage, wrongWelcome,
                            {QStringLiteral("point-1"), QStringLiteral("point-2")}));
    QVERIFY(!verifier.begin(beginMessage, welcome(), {QStringLiteral("point-1")}));
}

void TestForwardSnapshotTransfer::rejectsMalformedAndOversizedMessages()
{
    PointSnapshotBoundary parsed;
    auto compact = boundary(QStringLiteral("BeginPointSnapshot"), 200000, 782);
    compact[QStringLiteral("schemaVersion")] = 2;
    QVERIFY(PointSnapshotTransferCodec::decodeBegin(bytes(compact), &parsed));
    QCOMPARE(parsed.pointCount, 200000);
    compact[QStringLiteral("pointCount")] = 200001;
    QVERIFY(!PointSnapshotTransferCodec::decodeBegin(bytes(compact), &parsed));
    auto invalidBegin = boundary(QStringLiteral("BeginPointSnapshot"));
    invalidBegin.insert(QStringLiteral("chunkCount"), 0);
    QVERIFY(!PointSnapshotTransferCodec::decodeBegin(bytes(invalidBegin), &parsed));
    invalidBegin = boundary(QStringLiteral("BeginPointSnapshot"));
    invalidBegin.insert(QStringLiteral("nextSequence"), QStringLiteral("042"));
    QVERIFY(!PointSnapshotTransferCodec::decodeBegin(bytes(invalidBegin), &parsed));
    PointSnapshotChunk parsedChunk;
    auto invalidChunk = chunk(0, {point(QStringLiteral("point-1"), QStringLiteral("binding-1"))});
    invalidChunk.insert(QStringLiteral("extra"), true);
    QVERIFY(!PointSnapshotTransferCodec::decodeChunk(bytes(invalidChunk), &parsedChunk));
    invalidChunk = chunk(0, {point(QStringLiteral("point-1"), QStringLiteral("binding-1"))});
    auto points = invalidChunk.value(QStringLiteral("points")).toArray();
    auto badPoint = points[0].toObject();
    badPoint.insert(QStringLiteral("sourceTime"), QStringLiteral("unknown"));
    points[0] = badPoint;
    invalidChunk.insert(QStringLiteral("points"), points);
    QVERIFY(!PointSnapshotTransferCodec::decodeChunk(bytes(invalidChunk), &parsedChunk));
    QVERIFY(!PointSnapshotTransferCodec::decodeChunk(
        QByteArray(PointSnapshotTransferCodec::MaximumPayloadBytes + 1, 'x'), &parsedChunk));
}

void TestForwardSnapshotTransfer::acceptsEmptySnapshot()
{
    PointSnapshotVerifier verifier;
    QVERIFY(verifier.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"), 0, 0)),
                           welcome(), {}));
    QVERIFY(!verifier.isComplete());
    auto emptyCursor = cursor();
    emptyCursor.sourceGenerations.clear();
    QVERIFY(verifier.finish(bytes(end(digest({}), 0, 0)), emptyCursor));
    QVERIFY(verifier.isComplete());
}

void TestForwardSnapshotTransfer::acceptsAdaptiveChunkSizeAndRejectsBindingConflict()
{
    auto beginObject = boundary(QStringLiteral("BeginPointSnapshot"), 2, 1);
    const auto oneChunk = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                QStringLiteral("binding-1")),
                                          point(QStringLiteral("point-2"),
                                                QStringLiteral("binding-2"))}));
    PointSnapshotVerifier verifier;
    PointSnapshotChunk staging;
    QVERIFY(verifier.begin(bytes(beginObject), welcome(),
                           {QStringLiteral("point-1"), QStringLiteral("point-2")}));
    QVERIFY(verifier.acceptChunk(oneChunk, &staging));
    QVERIFY(verifier.finish(bytes(end(digest({oneChunk}), 2, 1)), cursor()));

    const auto conflict = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                              QStringLiteral("binding-1"), QStringLiteral("3")),
                                        point(QStringLiteral("point-2"),
                                              QStringLiteral("binding-1"), QStringLiteral("4"))}));
    QVERIFY(verifier.begin(bytes(beginObject), welcome(),
                           {QStringLiteral("point-1"), QStringLiteral("point-2")}));
    QVERIFY(!verifier.acceptChunk(conflict, &staging));
    auto tinyWelcome = welcome();
    tinyWelcome.maxBatchBytes = 1;
    QVERIFY(!verifier.begin(bytes(beginObject), tinyWelcome,
                            {QStringLiteral("point-1"), QStringLiteral("point-2")}));
}

void TestForwardSnapshotTransfer::stagesWholeImageOnlyAfterVerification()
{
    PointSnapshotStaging staging;
    const QHash<QString, TrustedSnapshotBinding> ownership{
        {QStringLiteral("point-1"), {QStringLiteral("binding-1"), QStringLiteral("channel-1")}},
        {QStringLiteral("point-2"), {QStringLiteral("binding-2"), QStringLiteral("channel-1")}}};
    const QByteArray first = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                  QStringLiteral("binding-1"))}));
    const QByteArray second = bytes(chunk(1, {point(QStringLiteral("point-2"),
                                                   QStringLiteral("binding-2"))}));
    PointSnapshotImage image;
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"))),
                          welcome(), ownership));
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QVERIFY(staging.acceptChunk(first, welcome()));
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QVERIFY(staging.acceptChunk(second, welcome()));
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QVERIFY(staging.finish(bytes(end(digest({first, second}))), cursor(), welcome()));
    QVERIFY(staging.isComplete());
    QVERIFY(staging.takeCompleted(welcome(), &image));
    QVERIFY(!staging.isComplete());
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QCOMPARE(image.points.size(), 2);
    QVERIFY(image.points.contains(QStringLiteral("point-1")));
    QVERIFY(image.points.contains(QStringLiteral("point-2")));
    QCOMPARE(image.points.value(QStringLiteral("point-1")).receivedTime.seconds, qint64{123});
    QVERIFY(!image.points.value(QStringLiteral("point-1")).sourceTime.has_value());
    QCOMPARE(image.sourceGenerations.value(QStringLiteral("binding-2")), quint64{3});
    QCOMPARE(image.nextSequence, quint64{42});
    PointBatchSequenceGate gate;
    QCOMPARE(gate.nextSequence(), quint64{0});
    QVERIFY(gate.establishFromSnapshot(image.identity, image.nextSequence,
                                       image.sourceGenerations));
    QCOMPARE(gate.nextSequence(), quint64{42});
}

void TestForwardSnapshotTransfer::discardsStagingOnOwnershipAndSessionChange()
{
    PointSnapshotStaging staging;
    const QHash<QString, TrustedSnapshotBinding> ownership{
        {QStringLiteral("point-1"), {QStringLiteral("binding-1"), QStringLiteral("channel-1")}},
        {QStringLiteral("point-2"), {QStringLiteral("binding-2"), QStringLiteral("channel-1")}}};
    const QByteArray first = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                  QStringLiteral("binding-1"))}));
    const QByteArray wrongBinding = bytes(chunk(1, {point(QStringLiteral("point-2"),
                                                         QStringLiteral("other-binding"))}));
    auto channelPoint = point(QStringLiteral("point-2"), QStringLiteral("binding-2"));
    channelPoint.insert(QStringLiteral("channelId"), QStringLiteral("channel-2"));
    const QByteArray wrongChannel = bytes(chunk(1, {channelPoint}));
    PointSnapshotImage image;
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"))),
                          welcome(), ownership));
    QVERIFY(staging.acceptChunk(first, welcome()));
    QVERIFY(!staging.acceptChunk(wrongBinding, welcome()));
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"))),
                          welcome(), ownership));
    QVERIFY(staging.acceptChunk(first, welcome()));
    auto changed = welcome();
    changed.sessionEpoch = 2;
    QVERIFY(!staging.acceptChunk(wrongChannel, changed));
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"))),
                          welcome(), ownership));
    QVERIFY(staging.acceptChunk(first, welcome()));
    QVERIFY(!staging.acceptChunk(wrongChannel, welcome()));
    QVERIFY(!staging.takeCompleted(welcome(), &image));

    QHash<QString, TrustedSnapshotBinding> contradictory = ownership;
    contradictory[QStringLiteral("point-2")] = {QStringLiteral("binding-1"),
                                                  QStringLiteral("channel-2")};
    QVERIFY(!staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"))),
                           welcome(), contradictory));
}

void TestForwardSnapshotTransfer::discardsStagingOnDigestFailure()
{
    PointSnapshotStaging staging;
    const QHash<QString, TrustedSnapshotBinding> ownership{
        {QStringLiteral("point-1"), {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}};
    const QByteArray only = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                 QStringLiteral("binding-1"))}));
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"), 1, 1)),
                          welcome(), ownership));
    QVERIFY(staging.acceptChunk(only, welcome()));
    auto oneCursor = cursor();
    oneCursor.sourceGenerations.remove(QStringLiteral("binding-2"));
    QVERIFY(!staging.finish(bytes(end(QByteArray(64, '0'), 1, 1)),
                            oneCursor, welcome()));
    PointSnapshotImage image;
    QVERIFY(!staging.takeCompleted(welcome(), &image));
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"), 1, 1)),
                          welcome(), ownership));
    QVERIFY(staging.acceptChunk(only, welcome()));
    QVERIFY(staging.finish(bytes(end(digest({only}), 1, 1)), oneCursor, welcome()));
    QVERIFY(staging.takeCompleted(welcome(), &image));
    QCOMPARE(image.points.size(), 1);

    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"), 1, 1)),
                          welcome(), ownership));
    QVERIFY(staging.acceptChunk(only, welcome()));
    QVERIFY(staging.finish(bytes(end(digest({only}), 1, 1)), oneCursor, welcome()));
    auto changed = welcome();
    changed.sessionEpoch = 2;
    QVERIFY(!staging.takeCompleted(changed, &image));
    QVERIFY(!staging.takeCompleted(welcome(), &image));
}

void TestForwardSnapshotTransfer::stagesEmptySnapshot()
{
    PointSnapshotStaging staging;
    QVERIFY(staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"), 0, 0)),
                          welcome(), {}));
    auto emptyCursor = cursor();
    emptyCursor.sourceGenerations.clear();
    QVERIFY(staging.finish(bytes(end(digest({}), 0, 0)), emptyCursor, welcome()));
    PointSnapshotImage image;
    QVERIFY(staging.takeCompleted(welcome(), &image));
    QVERIFY(image.points.isEmpty());
    QCOMPARE(image.nextSequence, quint64{42});
}

void TestForwardSnapshotTransfer::installsOnlyWithCurrentSessionAndPublishedOwnership()
{
    const QHash<QString, TrustedSnapshotBinding> ownership{
        {QStringLiteral("point-1"), {QStringLiteral("binding-1"), QStringLiteral("channel-1")}}};
    const QByteArray only = bytes(chunk(0, {point(QStringLiteral("point-1"),
                                                 QStringLiteral("binding-1"))}));
    auto oneCursor = cursor();
    oneCursor.sourceGenerations.remove(QStringLiteral("binding-2"));
    auto stage = [&] {
        PointSnapshotStaging staging;
        PointSnapshotImage image;
        if (!staging.begin(bytes(boundary(QStringLiteral("BeginPointSnapshot"), 1, 1)),
                           welcome(), ownership)
            || !staging.acceptChunk(only, welcome())
            || !staging.finish(bytes(end(digest({only}), 1, 1)),
                               oneCursor, welcome())
            || !staging.takeCompleted(welcome(), &image))
            return PointSnapshotImage{};
        return image;
    };
    powercommscada::realtime::PointPartitionStore partition;
    PointBatchSequenceGate gate;
    QVERIFY(!partition.readSnapshot());
    QCOMPARE(gate.nextSequence(), quint64{0});
    auto staleWelcome = welcome();
    staleWelcome.sessionEpoch = 2;
    QVERIFY(!PointSnapshotInstaller::install(stage(), staleWelcome, ownership,
                                             &partition, &gate));
    QVERIFY(!partition.readSnapshot());
    QCOMPARE(gate.nextSequence(), quint64{0});

    QVERIFY(PointSnapshotInstaller::install(stage(), welcome(), ownership,
                                            &partition, &gate));
    const auto installed = partition.readSnapshot();
    QVERIFY(installed);
    QCOMPARE(installed->points.size(), 1);
    QCOMPARE(installed->points.value(QStringLiteral("point-1")).receivedTime.seconds,
             qint64{123});
    QCOMPARE(std::get<powercommscada::realtime::DoublePointState>(
                 installed->points.value(QStringLiteral("point-1")).value),
             powercommscada::realtime::DoublePointState::On);
    QCOMPARE(gate.nextSequence(), quint64{42});

    auto wrongOwnership = ownership;
    wrongOwnership[QStringLiteral("point-1")].channelId = QStringLiteral("channel-2");
    QVERIFY(!PointSnapshotInstaller::install(stage(), welcome(), wrongOwnership,
                                             &partition, &gate));
    QVERIFY(partition.readSnapshot() == installed);
    QCOMPARE(gate.nextSequence(), quint64{42});

    auto wrongStream = stage();
    wrongStream.identity.streamId = QStringLiteral("other-stream");
    QVERIFY(!PointSnapshotInstaller::install(std::move(wrongStream), welcome(),
                                             ownership, &partition, &gate));
    QVERIFY(partition.readSnapshot() == installed);
    QCOMPARE(gate.nextSequence(), quint64{42});
}

void TestForwardSnapshotTransfer::coverageRequiresFullDirectoryAndIndependentCapability()
{
    using namespace powercommscada::realtime;
    const QHash<QString, TrustedSnapshotBinding> bindings{
        {"point-1", {"binding-1", "channel-1", "iec104", "doublePoint", 3}},
        {"point-2", {"binding-2", "channel-1", "iec104", "doublePoint", 3}}};
    QVector<PowerComm::ForwardWire::PointCoverageBinding> catalog;
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it)
        catalog.append({it.key(), it->bindingId, it->channelId, it->sourceProtocol, it->valueKind, it->typeId});
    const auto catalogDigest = PowerComm::ForwardWire::pointCoverageCatalogDigest(
        u"project-1", u"revision-1", u"node-1", catalog);
    auto begin = boundary("BeginPointSnapshot", 2, 1);
    begin["schemaVersion"] = 3; begin["catalogSha256"] = QString::fromLatin1(catalogDigest.toHex());
    auto present = point("point-1", "binding-1"); present["availability"] = "current";
    const QJsonObject missing{{"pointId", "point-2"}, {"bindingId", "binding-2"},
        {"channelId", "channel-1"}, {"availability", "missingFirstValue"}};
    auto part = chunk(0, {present, missing}); part["schemaVersion"] = 3;
    const auto raw = bytes(part);
    auto finish = end(digest({raw}), 2, 1); finish["schemaVersion"] = 3;
    finish["catalogSha256"] = begin["catalogSha256"];
    auto authority = welcome();
    PointSnapshotStaging staging;
    QVERIFY(!staging.begin(bytes(begin), authority, bindings));
    authority.negotiatedCapabilities = {"pointDisplaySubsetV1"};
    QVERIFY(!staging.begin(bytes(begin), authority, bindings));
    authority.negotiatedCapabilities.insert("pointDependencyIsolationV1");
    QVERIFY(!staging.begin(bytes(begin), authority, bindings, nullptr, PointSnapshotScope::AllowSubset));
    auto wrong = begin; wrong["catalogSha256"] = QString(64, 'a');
    QVERIFY(!staging.begin(bytes(wrong), authority, bindings));
    QString error;
    QVERIFY2(staging.begin(bytes(begin), authority, bindings, &error), qPrintable(error));
    QVERIFY2(staging.acceptChunk(raw, authority, &error), qPrintable(error));
    auto compact = cursor(); compact.sourceGenerations.clear(); compact.generationsFromSnapshot = true;
    QVERIFY2(staging.finish(bytes(finish), compact, authority, &error), qPrintable(error));
    PointSnapshotImage image;
    QVERIFY(staging.takeCompleted(authority, &image));
    QCOMPARE(image.points.size(), 2); QCOMPARE(image.sourceGenerations.size(), 1);
    QVERIFY(!image.points["point-2"].observed);
    PointPartitionStore store; PointBatchSequenceGate gate;
    QVERIFY2(PointSnapshotInstaller::install(image, authority, bindings, &store, &gate, &error), qPrintable(error));
    QCOMPARE(store.readView().pointCount(), 1); QCOMPARE(store.readView().coveredPointCount(), 2);
    QVERIFY(store.readView().evidence(u"point-1")->available());
    QVERIFY(!store.readView().evidence(u"point-2")->observation);
    auto invented = missing; invented["sourceGeneration"] = "0";
    part["points"] = QJsonArray{present, invented};
    PointSnapshotChunk decoded;
    QVERIFY(!PointSnapshotTransferCodec::decodeChunk(bytes(part), &decoded));
    part["points"] = QJsonArray{present, present};
    QVERIFY(staging.begin(bytes(begin), authority, bindings));
    QVERIFY(!staging.acceptChunk(bytes(part), authority));
}

QTEST_MAIN(TestForwardSnapshotTransfer)
#include "test_forward_snapshot_transfer.moc"
