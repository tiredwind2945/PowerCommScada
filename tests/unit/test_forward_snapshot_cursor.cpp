#include "powercommscada/integration/forward/PointSnapshotCursor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <limits>

using namespace powercommscada::integration::forward_;

namespace {

QJsonObject cursorObject()
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("PointSnapshotCursor")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
        {QStringLiteral("streamId"), QStringLiteral("stream-1")},
        {QStringLiteral("snapshotId"), QStringLiteral("snapshot-1")},
        {QStringLiteral("nextSequence"), QStringLiteral("42")},
        {QStringLiteral("sourceGenerations"), QJsonArray{
            QJsonObject{{QStringLiteral("bindingId"), QStringLiteral("binding-1")},
                        {QStringLiteral("generation"), QStringLiteral("3")}}}},
    };
}

bool decode(const QJsonObject &object, PointSnapshotCursor *output)
{
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return PointSnapshotCursorCodec::decode(payload, output);
}

}  // namespace

class TestForwardSnapshotCursor : public QObject
{
    Q_OBJECT

private slots:
    void decodesCursorAndSeedsGateOnlyAfterExplicitTrust();
    void rejectsMalformedAndDuplicateSources();
    void boundsPayloadAndUnsignedValues();
};

void TestForwardSnapshotCursor::decodesCursorAndSeedsGateOnlyAfterExplicitTrust()
{
    PointSnapshotCursor cursor;
    QVERIFY(decode(cursorObject(), &cursor));
    QCOMPARE(cursor.identity.projectId, QStringLiteral("project-1"));
    QCOMPARE(cursor.snapshotId, QStringLiteral("snapshot-1"));
    QCOMPARE(cursor.nextSequence, quint64{42});
    QCOMPARE(cursor.sourceGenerations.value(QStringLiteral("binding-1")), quint64{3});

    PointBatchSequenceGate gate;
    QCOMPARE(gate.nextSequence(), quint64{0});
    // Only the caller can attest machine identity and completed snapshot application.
    QVERIFY(gate.establishFromSnapshot(cursor.identity, cursor.nextSequence,
                                       cursor.sourceGenerations));
    QCOMPARE(gate.nextSequence(), quint64{42});
}

void TestForwardSnapshotCursor::rejectsMalformedAndDuplicateSources()
{
    PointSnapshotCursor cursor;
    QVERIFY(decode(cursorObject(), &cursor));
    QJsonObject object = cursorObject();
    object.insert(QStringLiteral("unknown"), true);
    QVERIFY(!decode(object, &cursor));
    QCOMPARE(cursor.snapshotId, QStringLiteral("snapshot-1"));
    QCOMPARE(cursor.nextSequence, quint64{42});

    object = cursorObject();
    object.insert(QStringLiteral("protocolVersion"), QStringLiteral("2"));
    QVERIFY(!decode(object, &cursor));

    object = cursorObject();
    object.insert(QStringLiteral("streamId"), QStringLiteral("bad stream"));
    QVERIFY(!decode(object, &cursor));

    object = cursorObject();
    object.insert(QStringLiteral("nextSequence"), QStringLiteral("042"));
    QVERIFY(!decode(object, &cursor));

    object = cursorObject();
    QJsonArray generations = object.value(QStringLiteral("sourceGenerations")).toArray();
    generations.append(QJsonObject{
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("generation"), QStringLiteral("4")}});
    object.insert(QStringLiteral("sourceGenerations"), generations);
    QVERIFY(!decode(object, &cursor));

    object = cursorObject();
    generations = object.value(QStringLiteral("sourceGenerations")).toArray();
    generations[0] = QJsonObject{
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("generation"), QStringLiteral("-1")}};
    object.insert(QStringLiteral("sourceGenerations"), generations);
    QVERIFY(!decode(object, &cursor));
}

void TestForwardSnapshotCursor::boundsPayloadAndUnsignedValues()
{
    PointSnapshotCursor cursor;
    QJsonObject zero = cursorObject();
    zero.insert(QStringLiteral("nextSequence"), QStringLiteral("0"));
    zero.insert(QStringLiteral("sourceGenerations"), QJsonArray{});
    QVERIFY(decode(zero, &cursor));
    QVERIFY(cursor.sourceGenerations.isEmpty());
    QJsonObject object = cursorObject();
    object.insert(QStringLiteral("nextSequence"),
                  QString::number(std::numeric_limits<quint64>::max()));
    QVERIFY(decode(object, &cursor));
    QCOMPARE(cursor.nextSequence, std::numeric_limits<quint64>::max());

    object.insert(QStringLiteral("nextSequence"),
                  QStringLiteral("18446744073709551616"));
    QVERIFY(!decode(object, &cursor));

    QByteArray oversized(PointSnapshotCursorCodec::MaximumPayloadBytes + 1, ' ');
    QVERIFY(!PointSnapshotCursorCodec::decode(oversized, &cursor));

    object = cursorObject();
    QJsonArray generations;
    for (qsizetype index = 0;
         index <= PointBatchSequenceGate::MaximumSourceBindings; ++index) {
        generations.append(QJsonObject{
            {QStringLiteral("bindingId"), QStringLiteral("binding-%1").arg(index)},
            {QStringLiteral("generation"), QStringLiteral("1")}});
    }
    object.insert(QStringLiteral("sourceGenerations"), generations);
    QVERIFY(!decode(object, &cursor));
}

QTEST_GUILESS_MAIN(TestForwardSnapshotCursor)
#include "test_forward_snapshot_cursor.moc"
