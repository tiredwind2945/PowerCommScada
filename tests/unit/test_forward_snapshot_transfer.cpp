#include "powercommscada/integration/forward/PointSnapshotTransfer.h"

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
    void completesOnlyAfterExactChunksAndCursor();
    void rejectsMissingDuplicateAndUnexpectedPoints();
    void rejectsDigestCursorAndContextMismatch();
    void rejectsMalformedAndOversizedMessages();
    void acceptsEmptySnapshot();
    void acceptsAdaptiveChunkSizeAndRejectsBindingConflict();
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

QTEST_MAIN(TestForwardSnapshotTransfer)
#include "test_forward_snapshot_transfer.moc"
