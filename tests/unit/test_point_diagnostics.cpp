#include "powercommscada/diagnostics/PointDiagnostics.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <algorithm>
#include <limits>

using namespace powercommscada;
using namespace powercommscada::diagnostics;

namespace {
PublishedPointConfiguration configuration()
{
    return {QStringLiteral("project-1"), QStringLiteral("point-1"), QStringLiteral("revision-1"),
        QStringLiteral("开关位置"), QString(), QStringLiteral("doublePoint"),
        {{QStringLiteral("node-1"), QStringLiteral("channel-1"), QStringLiteral("采集通道"),
          QStringLiteral("binding-1"), true}}};
}

std::shared_ptr<realtime::PointPartitionSnapshot> snapshot()
{
    auto result = std::make_shared<realtime::PointPartitionSnapshot>();
    result->identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-1"), QStringLiteral("stream-1")};
    result->snapshotId = QStringLiteral("snapshot-1");
    result->sessionEpoch = 9;
    result->nextSequence = std::numeric_limits<quint64>::max();
    result->sourceGenerations.insert(QStringLiteral("binding-1"), std::numeric_limits<quint64>::max());
    realtime::PointState point;
    point.pointId = QStringLiteral("point-1");
    point.bindingId = QStringLiteral("binding-1");
    point.channelId = QStringLiteral("channel-1");
    point.sourceGeneration = std::numeric_limits<quint64>::max();
    point.value = realtime::DoublePointState::Indeterminate;
    point.quality = {realtime::Validity::Suspect, realtime::Freshness::Fresh, true, true,
        realtime::RawQuality{QStringLiteral("iec104"), std::numeric_limits<quint64>::max()}};
    point.sourceTime = realtime::SourceInstant{{1700000000, 123456789}, realtime::TimePrecision::Nanosecond, false};
    point.receivedTime = {1800000000, 987654321};
    result->points.insert(point.pointId, point);
    auto other = point;
    other.pointId = QStringLiteral("point-other");
    other.value = QStringLiteral("PRIVATE-OTHER-POINT-VALUE");
    result->points.insert(other.pointId, other);
    return result;
}

RuntimeObservation observation(std::shared_ptr<const realtime::PointPartitionSnapshot> input = snapshot())
{
    return {true, true, true, QStringLiteral("revision-1"), QStringLiteral("revision-1"), 9, std::move(input)};
}

PointDiagnosticsResult query(PublishedPointConfiguration config, RuntimeObservation runtime)
{
    PointDiagnosticsService service(
        [config = std::move(config)](QStringView, QStringView) {
            return PointConfigurationResult{PointDiagnosticsOutcome::Success, config};
        },
        [runtime = std::move(runtime)](QStringView, QStringView) { return runtime; });
    return service.query(u"project-1", u"point-1");
}
}

class PointDiagnosticsTest final : public QObject {
    Q_OBJECT
private slots:
    void currentMetadataPreservesIdentityQualityAndIndependentTimes();
    void partitionedProjectionUsesOnlyRequestedPartition();
    void sourceTimeAbsenceIsNotFilledWithReceiveTime();
    void unavailableAmbiguousDisabledAndUnpublishedNeverInventAnObservation();
    void offlineAndSynchronizationAreSeparateFromProviderFailure();
    void mismatches_data();
    void mismatches();
    void missingPointAndStaleQualityCannotBeCurrent();
    void invalidConfigurationAndForeignObservationFailClosed();
    void invalidRuntimeMetadata_data();
    void invalidRuntimeMetadata();
};

void PointDiagnosticsTest::partitionedProjectionUsesOnlyRequestedPartition()
{
    using namespace PowerComm::ForwardWire;
    const auto plan = buildRuntimePartitionPlan("project-1", "revision-1", "node-1", 1,
        {{"point-1", "binding-1", "channel-1"}, {"point-other", "binding-2", "channel-2"}});
    QVERIFY(plan);
    auto store = std::make_shared<realtime::PartitionedPointStore>(*plan);
    QVERIFY(store->openSession("instance-1", 9));
    const auto partition = std::find_if(plan->partitions.cbegin(), plan->partitions.cend(),
        [](const auto &candidate) { return candidate.channelId == "channel-1"; });
    QVERIFY(partition != plan->partitions.cend());
    auto value = snapshot(); value->points.remove("point-other");
    const auto cursor = *store->cursor(partition->partitionId);
    QVERIFY(store->installSnapshot(cursor, *value));
    QVERIFY(store->completeSynchronization(cursor, {value->identity.streamId, value->snapshotId, value->nextSequence}));
    auto runtime = observation(); runtime.partitionedStore = store;
    auto result = query(configuration(), runtime);
    QVERIFY(result.succeeded()); QCOMPARE(result.report->availability, PointDiagnosticAvailability::Current);
    QVERIFY(result.report->runtime->snapshot->point);
    QVERIFY(store->resynchronize(cursor));
    result = query(configuration(), runtime);
    QVERIFY(result.succeeded()); QCOMPARE(result.report->availability, PointDiagnosticAvailability::Stale);
    QVERIFY(result.report->issues.contains("stale_observation"));
}

void PointDiagnosticsTest::currentMetadataPreservesIdentityQualityAndIndependentTimes()
{
    QString calledProject, calledNode;
    const auto input = snapshot();
    input->points[QStringLiteral("point-1")].value = QStringLiteral("PRIVATE-QUERIED-POINT-VALUE");
    PointDiagnosticsService service([](QStringView project, QStringView point) {
        if (project != u"project-1" || point != u"point-1") return PointConfigurationResult{};
        return PointConfigurationResult{PointDiagnosticsOutcome::Success, configuration()};
    }, [&calledProject, &calledNode, input](QStringView project, QStringView node) {
        calledProject = project.toString(); calledNode = node.toString();
        return observation(input);
    });
    const auto result = service.query(u"project-1", u"point-1");
    QVERIFY(result.succeeded());
    QCOMPARE(calledProject, QStringLiteral("project-1"));
    QCOMPARE(calledNode, QStringLiteral("node-1"));
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::Current);
    QVERIFY(result.report->issues.isEmpty());
    const auto json = pointDiagnosticsReportToJson(*result.report);
    const auto runtime = json.value(QStringLiteral("runtime")).toObject();
    QCOMPARE(runtime.value(QStringLiteral("reportedRevision")).toString(), QStringLiteral("revision-1"));
    const auto actual = runtime.value(QStringLiteral("snapshot")).toObject();
    QCOMPARE(actual.value(QStringLiteral("nextSequence")).toString(), QStringLiteral("18446744073709551615"));
    const auto point = actual.value(QStringLiteral("point")).toObject();
    QCOMPARE(point.value(QStringLiteral("pointId")).toString(), QStringLiteral("point-1"));
    QCOMPARE(point.value(QStringLiteral("sourceGeneration")).toString(), QStringLiteral("18446744073709551615"));
    QCOMPARE(point.value(QStringLiteral("sourceTime")).toObject().value(QStringLiteral("seconds")).toString(), QStringLiteral("1700000000"));
    QCOMPARE(point.value(QStringLiteral("sourceTime")).toObject().value(QStringLiteral("nanos")).toInt(), 123456789);
    QCOMPARE(point.value(QStringLiteral("sourceTime")).toObject().value(QStringLiteral("trust")).toString(), QStringLiteral("untrusted"));
    QCOMPARE(point.value(QStringLiteral("receivedTime")).toObject().value(QStringLiteral("seconds")).toString(), QStringLiteral("1800000000"));
    const auto quality = point.value(QStringLiteral("quality")).toObject();
    QCOMPARE(quality.value(QStringLiteral("validity")).toString(), QStringLiteral("suspect"));
    QVERIFY(quality.value(QStringLiteral("test")).toBool());
    QVERIFY(quality.value(QStringLiteral("substituted")).toBool());
    QCOMPARE(quality.value(QStringLiteral("raw")).toObject().value(QStringLiteral("bits")).toString(), QStringLiteral("18446744073709551615"));
    QVERIFY(!point.contains(QStringLiteral("value")));
    const auto encoded = QJsonDocument(json).toJson(QJsonDocument::Compact);
    QVERIFY(!encoded.contains("PRIVATE"));
    QVERIFY(!encoded.contains("point-other"));
}

void PointDiagnosticsTest::sourceTimeAbsenceIsNotFilledWithReceiveTime()
{
    auto input = snapshot();
    input->points[QStringLiteral("point-1")].sourceTime.reset();
    auto result = query(configuration(), observation(input));
    QVERIFY(result.succeeded());
    QVERIFY(!result.report->runtime->snapshot->point->sourceTime);
    const auto point = pointDiagnosticsReportToJson(*result.report).value(QStringLiteral("runtime"))
        .toObject().value(QStringLiteral("snapshot")).toObject().value(QStringLiteral("point")).toObject();
    QVERIFY(point.value(QStringLiteral("sourceTime")).isNull());
    QCOMPARE(point.value(QStringLiteral("receivedTime")).toObject().value(QStringLiteral("seconds")).toString(), QStringLiteral("1800000000"));
}

void PointDiagnosticsTest::unavailableAmbiguousDisabledAndUnpublishedNeverInventAnObservation()
{
    auto config = configuration();
    int observations = 0;
    PointDiagnosticsService service([&config](QStringView, QStringView) {
        return PointConfigurationResult{PointDiagnosticsOutcome::Success, config};
    }, [&observations](QStringView, QStringView) { ++observations; return observation(); });
    config.sources.append({QStringLiteral("node-2"), QStringLiteral("channel-2"), QStringLiteral("第二通道"), QStringLiteral("binding-2"), true});
    auto result = service.query(u"project-1", u"point-1");
    QVERIFY(result.succeeded());
    QCOMPARE(result.report->sourceStatus, PointDiagnosticSourceStatus::Ambiguous);
    QVERIFY(result.report->issues.contains(QStringLiteral("ambiguous_source")));
    QVERIFY(!result.report->runtime);
    QCOMPARE(observations, 0);
    for (auto &source : config.sources) source.enabled = false;
    result = service.query(u"project-1", u"point-1");
    QCOMPARE(result.report->sourceStatus, PointDiagnosticSourceStatus::Disabled);
    QVERIFY(result.report->issues.contains(QStringLiteral("disabled_source")));
    QCOMPARE(observations, 0);
    config.sources.clear();
    result = service.query(u"project-1", u"point-1");
    QVERIFY(result.report->issues.contains(QStringLiteral("missing_source")));
    config = configuration(); config.publishedRevision.clear();
    result = service.query(u"project-1", u"point-1");
    QVERIFY(result.report->issues.contains(QStringLiteral("no_published_revision")));
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::NoObservation);
    QCOMPARE(observations, 0);
    config = configuration();
    config.sources.append({QStringLiteral("node-2"), QStringLiteral("channel-2"), QStringLiteral("备用通道"), QStringLiteral("binding-2"), false});
    result = service.query(u"project-1", u"point-1");
    QVERIFY(result.succeeded());
    QCOMPARE(result.report->sourceStatus, PointDiagnosticSourceStatus::Enabled);
    QCOMPARE(result.report->published.sources.size(), 2);
    QCOMPARE(observations, 1);
}

void PointDiagnosticsTest::offlineAndSynchronizationAreSeparateFromProviderFailure()
{
    auto retained = snapshot(); retained->availability = realtime::PartitionAvailability::Stale;
    auto runtime = observation(retained);
    runtime.nodeOnline = false; runtime.projectRegistered = false;
    runtime.expectedRevision.clear(); runtime.reportedRevision.clear(); runtime.authenticatedSessionEpoch = 0;
    auto result = query(configuration(), runtime);
    QVERIFY(result.succeeded());
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::Offline);
    QVERIFY(result.report->issues.contains(QStringLiteral("node_offline")));
    QVERIFY(result.report->issues.contains(QStringLiteral("stale_observation")));
    QVERIFY(result.report->runtime->snapshot->point);
    runtime.snapshot.reset();
    result = query(configuration(), runtime);
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::Offline);
    QVERIFY(result.report->issues.contains(QStringLiteral("no_observation")));
    runtime = observation(nullptr);
    result = query(configuration(), runtime);
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::AwaitingSync);
    QVERIFY(result.report->issues.contains(QStringLiteral("awaiting_sync")));
    runtime.available = false;
    result = query(configuration(), runtime);
    QCOMPARE(result.outcome, PointDiagnosticsOutcome::Unavailable);
    QVERIFY(!result.report);
}

void PointDiagnosticsTest::mismatches_data()
{
    QTest::addColumn<QString>("mutation");
    QTest::addColumn<QString>("issue");
    for (const auto &name : {"project_not_registered", "expected_revision_mismatch", "reported_revision_mismatch",
                            "snapshot_revision_mismatch", "session_epoch_mismatch", "binding_mismatch",
                            "channel_mismatch", "source_generation_mismatch", "missing_generation"}) {
        const auto issue = QString::fromLatin1(name);
        QTest::newRow(name) << issue << (issue == QStringLiteral("missing_generation")
            ? QStringLiteral("source_generation_mismatch") : issue);
    }
}

void PointDiagnosticsTest::mismatches()
{
    QFETCH(QString, mutation);
    QFETCH(QString, issue);
    auto input = snapshot();
    auto runtime = observation(input);
    if (mutation == QStringLiteral("project_not_registered")) runtime.projectRegistered = false;
    else if (mutation == QStringLiteral("expected_revision_mismatch")) runtime.expectedRevision = QStringLiteral("revision-2");
    else if (mutation == QStringLiteral("reported_revision_mismatch")) runtime.reportedRevision = QStringLiteral("revision-2");
    else if (mutation == QStringLiteral("snapshot_revision_mismatch")) input->identity.configRevision = QStringLiteral("revision-2");
    else if (mutation == QStringLiteral("session_epoch_mismatch")) runtime.authenticatedSessionEpoch = 10;
    else if (mutation == QStringLiteral("binding_mismatch")) input->points[QStringLiteral("point-1")].bindingId = QStringLiteral("binding-2");
    else if (mutation == QStringLiteral("channel_mismatch")) input->points[QStringLiteral("point-1")].channelId = QStringLiteral("channel-2");
    else if (mutation == QStringLiteral("source_generation_mismatch")) input->points[QStringLiteral("point-1")].sourceGeneration = 1;
    else if (mutation == QStringLiteral("missing_generation")) input->sourceGenerations.clear();
    const auto result = query(configuration(), runtime);
    QVERIFY(result.succeeded());
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::AwaitingSync);
    QVERIFY2(result.report->issues.contains(issue), qPrintable(result.report->issues.join(u',')));
    QCOMPARE(result.report->published.publishedRevision, QStringLiteral("revision-1"));
    QCOMPARE(result.report->runtime->snapshot->configRevision, input->identity.configRevision);
    QCOMPARE(result.report->runtime->reportedRevision, runtime.reportedRevision);
}

void PointDiagnosticsTest::missingPointAndStaleQualityCannotBeCurrent()
{
    auto input = snapshot(); input->points.remove(QStringLiteral("point-1"));
    auto result = query(configuration(), observation(input));
    QVERIFY(result.succeeded());
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::AwaitingSync);
    QVERIFY(result.report->issues.contains(QStringLiteral("point_missing")));
    QVERIFY(!result.report->runtime->snapshot->point);
    input = snapshot(); input->availability = realtime::PartitionAvailability::Stale;
    result = query(configuration(), observation(input));
    QCOMPARE(result.report->availability, PointDiagnosticAvailability::Stale);
    for (const auto freshness : {realtime::Freshness::Stale, realtime::Freshness::Unknown}) {
        input = snapshot(); input->points[QStringLiteral("point-1")].quality.freshness = freshness;
        result = query(configuration(), observation(input));
        QCOMPARE(result.report->availability, PointDiagnosticAvailability::Stale);
        QVERIFY(result.report->issues.contains(freshness == realtime::Freshness::Stale
            ? QStringLiteral("quality_stale") : QStringLiteral("quality_unknown")));
    }
}

void PointDiagnosticsTest::invalidConfigurationAndForeignObservationFailClosed()
{
    int loads = 0;
    PointDiagnosticsService service([&loads](QStringView, QStringView) { ++loads; return PointConfigurationResult{}; }, {});
    QCOMPARE(service.query(u"project/1", u"point-1").outcome, PointDiagnosticsOutcome::InvalidRequest);
    QCOMPARE(service.query(u"-project", u"point-1").outcome, PointDiagnosticsOutcome::InvalidRequest);
    QCOMPARE(service.query(u"project-1", u"").outcome, PointDiagnosticsOutcome::InvalidRequest);
    QCOMPARE(loads, 0);
    QCOMPARE(service.query(u"project-1", u"point-1").outcome, PointDiagnosticsOutcome::Unavailable);
    auto config = configuration(); config.pointId = QStringLiteral("point-other");
    QCOMPARE(query(config, observation()).outcome, PointDiagnosticsOutcome::InvalidData);
    config = configuration(); config.sources.append(config.sources.first());
    QCOMPARE(query(config, observation()).outcome, PointDiagnosticsOutcome::InvalidData);
    for (const auto identity : {QStringLiteral("project"), QStringLiteral("node")}) {
        auto input = snapshot();
        if (identity == QStringLiteral("project")) input->identity.projectId = QStringLiteral("project-other");
        else input->identity.nodeId = QStringLiteral("node-other");
        auto result = query(configuration(), observation(input));
        QCOMPARE(result.outcome, PointDiagnosticsOutcome::InvalidData);
        QVERIFY(!result.report);
    }
    auto input = snapshot(); input->points[QStringLiteral("point-1")].sourceTime->instant.nanos = 1000000000;
    QCOMPARE(query(configuration(), observation(input)).outcome, PointDiagnosticsOutcome::InvalidData);
}

void PointDiagnosticsTest::invalidRuntimeMetadata_data()
{
    QTest::addColumn<QString>("mutation");
    for (const auto name : {"point_id", "binding_id", "channel_id", "quality_validity", "quality_freshness",
                           "received_nanos", "source_precision", "source_precision_alignment", "raw_protocol"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

void PointDiagnosticsTest::invalidRuntimeMetadata()
{
    QFETCH(QString, mutation);
    auto input = snapshot();
    auto &point = input->points[QStringLiteral("point-1")];
    if (mutation == QStringLiteral("point_id")) point.pointId = QStringLiteral("point-other");
    else if (mutation == QStringLiteral("binding_id")) point.bindingId = QStringLiteral("binding/1");
    else if (mutation == QStringLiteral("channel_id")) point.channelId = QStringLiteral("_channel-1");
    else if (mutation == QStringLiteral("quality_validity")) point.quality.validity = static_cast<realtime::Validity>(99);
    else if (mutation == QStringLiteral("quality_freshness")) point.quality.freshness = static_cast<realtime::Freshness>(99);
    else if (mutation == QStringLiteral("received_nanos")) point.receivedTime.nanos = 1000000000;
    else if (mutation == QStringLiteral("source_precision")) point.sourceTime->precision = static_cast<realtime::TimePrecision>(99);
    else if (mutation == QStringLiteral("source_precision_alignment")) point.sourceTime->precision = realtime::TimePrecision::Millisecond;
    else if (mutation == QStringLiteral("raw_protocol")) point.quality.raw->protocol = QString(65, u'p');
    const auto result = query(configuration(), observation(input));
    QCOMPARE(result.outcome, PointDiagnosticsOutcome::InvalidData);
    QVERIFY(!result.report);
}

QTEST_APPLESS_MAIN(PointDiagnosticsTest)
#include "test_point_diagnostics.moc"
