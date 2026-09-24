#include "powercommscada/integration/forward/PointResume.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {

PointStreamIdentity identity()
{
    return {QStringLiteral("project-1"), QStringLiteral("node-1"),
            QStringLiteral("instance-1"), QStringLiteral("revision-1"),
            QStringLiteral("stream-1")};
}

QJsonObject requestObject()
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ResumeFrom")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-1")},
        {QStringLiteral("streamId"), QStringLiteral("stream-1")},
        {QStringLiteral("sessionEpoch"), QStringLiteral("7")},
        {QStringLiteral("nextSequence"), QStringLiteral("12")},
    };
}

bool decode(const QJsonObject &object, ResumeFrom *request)
{
    return ResumeFromCodec::decode(
        QJsonDocument(object).toJson(QJsonDocument::Compact), request);
}

ForwardWelcome welcome()
{
    return {QStringLiteral("node-1"), QStringLiteral("instance-1"), 7, 4096,
            {{QStringLiteral("project-1"), QStringLiteral("revision-1")}}};
}

RetainedPointWindow window()
{
    return {identity(), 10, 15, true};
}

}  // namespace

class TestForwardResume : public QObject
{
    Q_OBJECT

private slots:
    void decodesStrictRequest();
    void fixesReplayBoundaryFromContiguousRetention();
    void reportsExplicitGaps();
    void rejectsUnauthorizedAndInvalidWindow();
};

void TestForwardResume::decodesStrictRequest()
{
    ResumeFrom request;
    QVERIFY(decode(requestObject(), &request));
    QCOMPARE(request.sessionEpoch, quint64{7});
    QCOMPARE(request.nextSequence, quint64{12});
    QCOMPARE(request.identity.streamId, QStringLiteral("stream-1"));

    QJsonObject bad = requestObject();
    bad.insert(QStringLiteral("projectOverride"), QStringLiteral("project-2"));
    QVERIFY(!decode(bad, &request));
    QCOMPARE(request.nextSequence, quint64{12});
    bad = requestObject();
    bad.insert(QStringLiteral("protocolVersion"), QStringLiteral("2"));
    QVERIFY(!decode(bad, &request));
    bad = requestObject();
    bad.insert(QStringLiteral("nextSequence"), QStringLiteral("012"));
    QVERIFY(!decode(bad, &request));
    bad = requestObject();
    bad.insert(QStringLiteral("sessionEpoch"), QStringLiteral("0"));
    QVERIFY(!decode(bad, &request));
    const QByteArray oversized(ResumeFromCodec::MaximumPayloadBytes + 1, ' ');
    QVERIFY(!ResumeFromCodec::decode(oversized, &request));
}

void TestForwardResume::fixesReplayBoundaryFromContiguousRetention()
{
    ResumeFrom request;
    QVERIFY(decode(requestObject(), &request));
    const auto result = PointResumeDecider::decide(request, welcome(), window());
    QCOMPARE(result.outcome, PointResumeOutcome::Replay);
    QCOMPARE(result.replayThroughExclusive, quint64{15});
    QByteArray encoded;
    QVERIFY(PointResumeResultCodec::encode(result, &encoded));
    const QJsonObject payload = QJsonDocument::fromJson(encoded).object();
    QCOMPARE(payload.value(QStringLiteral("messageType")).toString(),
             QStringLiteral("RecoveryBoundary"));
    QCOMPARE(payload.value(QStringLiteral("replayFrom")).toString(),
             QStringLiteral("12"));
    QCOMPARE(payload.value(QStringLiteral("replayThroughExclusive")).toString(),
             QStringLiteral("15"));

    request.nextSequence = 15;
    const auto caughtUp = PointResumeDecider::decide(request, welcome(), window());
    QCOMPARE(caughtUp.outcome, PointResumeOutcome::Replay);
    QCOMPARE(caughtUp.replayThroughExclusive, quint64{15});
}

void TestForwardResume::reportsExplicitGaps()
{
    ResumeFrom request;
    QVERIFY(decode(requestObject(), &request));
    request.nextSequence = 9;
    auto decision = PointResumeDecider::decide(request, welcome(), window());
    QCOMPARE(decision.outcome, PointResumeOutcome::DataGap);
    QCOMPARE(decision.gapReason, PointDataGapReason::RetentionExpired);
    QByteArray encoded;
    QVERIFY(PointResumeResultCodec::encode(decision, &encoded));
    QJsonObject payload = QJsonDocument::fromJson(encoded).object();
    QCOMPARE(payload.value(QStringLiteral("messageType")).toString(),
             QStringLiteral("DataGap"));
    QCOMPARE(payload.value(QStringLiteral("reason")).toString(),
             QStringLiteral("retentionExpired"));
    QVERIFY(payload.value(QStringLiteral("resnapshotRequired")).toBool());

    request.nextSequence = 16;
    decision = PointResumeDecider::decide(request, welcome(), window());
    QCOMPARE(decision.gapReason, PointDataGapReason::FutureCursor);

    request.nextSequence = 12;
    auto changed = window();
    changed.identity.streamId = QStringLiteral("stream-2");
    decision = PointResumeDecider::decide(request, welcome(), changed);
    QCOMPARE(decision.gapReason, PointDataGapReason::ContextChanged);

    changed = window();
    changed.contiguous = false;
    decision = PointResumeDecider::decide(request, welcome(), changed);
    QCOMPARE(decision.gapReason, PointDataGapReason::RetentionNotContiguous);
}

void TestForwardResume::rejectsUnauthorizedAndInvalidWindow()
{
    ResumeFrom request;
    QVERIFY(decode(requestObject(), &request));
    auto grant = welcome();
    grant.sessionEpoch = 8;
    auto decision = PointResumeDecider::decide(request, grant, window());
    QCOMPARE(decision.outcome, PointResumeOutcome::Unauthorized);
    QByteArray encoded = QByteArrayLiteral("unchanged");
    QVERIFY(!PointResumeResultCodec::encode(decision, &encoded));
    QCOMPARE(encoded, QByteArrayLiteral("unchanged"));

    grant = welcome();
    grant.expectedConfigRevisions.insert(QStringLiteral("project-1"),
                                         QStringLiteral("revision-2"));
    QCOMPARE(PointResumeDecider::decide(request, grant, window()).outcome,
             PointResumeOutcome::Unauthorized);

    auto invalid = window();
    invalid.retainedFrom = 16;
    decision = PointResumeDecider::decide(request, welcome(), invalid);
    QCOMPARE(decision.outcome, PointResumeOutcome::InvalidWindow);
    QVERIFY(!PointResumeResultCodec::encode(decision, &encoded));
}

QTEST_GUILESS_MAIN(TestForwardResume)
#include "test_forward_resume.moc"
