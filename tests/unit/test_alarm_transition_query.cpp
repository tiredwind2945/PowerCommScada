#include "powercommscada/alarm/AlarmTransitionQuery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTest>

#include <limits>
#include <utility>

using namespace powercommscada;

namespace {
alarm::AlarmTransitionQuery query()
{
    alarm::AlarmTransitionQuery result;
    result.projectId = QStringLiteral("project-1");
    result.pointId = QStringLiteral("point-1");
    result.from = {100, 0}; result.through = {101, 0};
    return result;
}
alarm::AlarmTransitionRecord record(quint64 ordinal,
    alarm::AlarmTransitionKind kind = alarm::AlarmTransitionKind::Activated,
    realtime::UtcInstant received = {50, 123456789},
    realtime::UtcInstant processed = {100, 42},
    QString revision = QStringLiteral("published-1"))
{
    alarm::AlarmTransitionRecord result;
    result.ordinal = ordinal;
    auto &rule = result.rule;
    rule.projectId = QStringLiteral("project-1"); rule.pointId = QStringLiteral("point-1");
    rule.nodeId = QStringLiteral("node-1"); rule.ruleId = QStringLiteral("rule-1");
    rule.ruleVersion = QStringLiteral("rule-version-1"); rule.configRevision = revision;
    rule.bindingId = QStringLiteral("binding-1"); rule.channelId = QStringLiteral("channel-1");
    auto &event = result.transition;
    event.transitionId = QStringLiteral("transition-%1").arg(ordinal);
    event.occurrenceId = QStringLiteral("occurrence-1");
    event.projectId = rule.projectId; event.pointId = rule.pointId;
    event.ruleId = rule.ruleId; event.ruleVersion = rule.ruleVersion;
    event.configRevision = rule.configRevision; event.kind = kind;
    event.inputId = QStringLiteral("input-%1").arg(ordinal); event.sequence = 7;
    event.identity = {rule.projectId, rule.nodeId, QStringLiteral("instance-1"),
        revision, QStringLiteral("stream-1")};
    event.point.pointId = rule.pointId; event.point.bindingId = rule.bindingId;
    event.point.channelId = rule.channelId; event.point.sourceGeneration = 3;
    event.point.value = kind != alarm::AlarmTransitionKind::Recovered;
    event.point.quality.validity = realtime::Validity::Good;
    event.point.quality.freshness = realtime::Freshness::Fresh;
    event.point.quality.raw = realtime::RawQuality{QStringLiteral("iec104"), 0x1234};
    event.point.sourceTime = realtime::SourceInstant{
        {7, 987654321}, realtime::TimePrecision::Nanosecond, false};
    event.point.receivedTime = received; event.processedTime = processed;
    if (kind == alarm::AlarmTransitionKind::Acknowledged) event.operatorId = QStringLiteral("operator-1");
    return result;
}
alarm::AlarmTransitionPage page(const QVector<alarm::AlarmTransitionRecord> &records)
{
    alarm::AlarmTransitionPage result;
    result.records = records; result.scannedCount = records.size();
    result.scannedThroughOrdinal = records.isEmpty() ? 0 : records.last().ordinal;
    return result;
}
QSet<QString> keys(const QJsonObject &object)
{
    const auto names = object.keys(); return {names.cbegin(), names.cend()};
}
}

class AlarmTransitionQueryTest final : public QObject
{
    Q_OBJECT
private slots:
    void snapshotRejectsPartialBrokenAndDuplicatedPages();
    void boundsRemainCorrectAtSignedTimestampExtremes();
    void rejectsMalformedScopesEnumsLimitsAndCursors();
    void timeBasisPreservesActualAcknowledgementAndInputTime();
    void retainedRulesAndHalfOpenNanosecondBounds();
    void emptyFilteredPagesHaveSafeContinuations();
    void validatesOrderingScopeUniqueIdentityAndBudgets();
    void serializationPreservesOriginalTypedEvidenceAndExactShape();
};

void AlarmTransitionQueryTest::snapshotRejectsPartialBrokenAndDuplicatedPages()
{
    auto first = page({record(1)}); first.nextAfterOrdinal = 1;
    auto last = page({record(3)});
    alarm::AlarmTransitionSnapshot snapshot{{first, last}};
    auto encoded = alarm::encodeAlarmTransitionSnapshotJson(query(), snapshot);
    QCOMPARE(encoded.value("recordCount").toInt(), 2);
    QCOMPARE(encoded.value("scannedCount").toInt(), 2);
    QVERIFY(encoded.value("complete").toBool());
    auto broken = snapshot; broken.pages.removeLast();
    QVERIFY(alarm::encodeAlarmTransitionSnapshotJson(query(), broken).isEmpty());
    broken = snapshot; broken.pages[0].nextAfterOrdinal.reset();
    QVERIFY(alarm::encodeAlarmTransitionSnapshotJson(query(), broken).isEmpty());
    broken = snapshot; broken.pages[1].records[0].transition.transitionId = first.records[0].transition.transitionId;
    QVERIFY(alarm::encodeAlarmTransitionSnapshotJson(query(), broken).isEmpty());
    auto suffix = query(); suffix.afterOrdinal = 1;
    QVERIFY(alarm::encodeAlarmTransitionSnapshotJson(suffix, snapshot).isEmpty());
    snapshot.pages = {{{}, 256, 256, 256}, {{}, 0, 256, std::nullopt}};
    QVERIFY(!alarm::encodeAlarmTransitionSnapshotJson(query(), snapshot).isEmpty());
    snapshot.pages.resize(alarm::MaximumAlarmExportPages + 1);
    QVERIFY(alarm::encodeAlarmTransitionSnapshotJson(query(), snapshot).isEmpty());
}

void AlarmTransitionQueryTest::boundsRemainCorrectAtSignedTimestampExtremes()
{
    auto value = query(); QVERIFY(alarm::validateAlarmTransitionQuery(value));
    const auto window = alarm::MaximumAlarmHistoryWindowSeconds;
    for (const auto start : {std::numeric_limits<qint64>::min(), qint64(-window),
            qint64(0), std::numeric_limits<qint64>::max() - window}) {
        value.from = {start, 17}; value.through = {start + window, 17};
        QVERIFY(alarm::validateAlarmTransitionQuery(value));
        value.through.nanos = 18;
        QVERIFY(!alarm::validateAlarmTransitionQuery(value));
        value.through.nanos = 16;
        QVERIFY(alarm::validateAlarmTransitionQuery(value));
    }
    value.from = {std::numeric_limits<qint64>::min(), 0};
    value.through = {std::numeric_limits<qint64>::max(), 999999999};
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    std::swap(value.from, value.through);
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value.from = {0, 999999999}; value.through = {window + 1, 0};
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value.from = {-1, 999999999}; value.through = {0, 0};
    QVERIFY(alarm::validateAlarmTransitionQuery(value));
    value.through = value.from;
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
}

void AlarmTransitionQueryTest::rejectsMalformedScopesEnumsLimitsAndCursors()
{
    const auto source = query();
    for (const auto field : {&alarm::AlarmTransitionQuery::projectId,
            &alarm::AlarmTransitionQuery::pointId, &alarm::AlarmTransitionQuery::configRevision,
            &alarm::AlarmTransitionQuery::ruleId}) {
        for (const auto invalid : {QStringLiteral("bad/id"), QStringLiteral(" space"),
                QString(65, u'x'), QStringLiteral("line\n")}) {
            auto value = source; value.*field = invalid;
            QVERIFY(!alarm::validateAlarmTransitionQuery(value));
        }
    }
    auto value = source; value.projectId.clear(); QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.pointId.clear(); QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.limit = 0; QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value.limit = 101; QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.from.nanos = 1000000000; QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.through.nanos = 1000000000; QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.afterOrdinal = std::numeric_limits<quint64>::max();
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.timeBasis = static_cast<alarm::AlarmHistoryTimeBasis>(9);
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
    value = source; value.kind = static_cast<alarm::AlarmTransitionKind>(9);
    QVERIFY(!alarm::validateAlarmTransitionQuery(value));
}

void AlarmTransitionQueryTest::timeBasisPreservesActualAcknowledgementAndInputTime()
{
    auto request = query();
    const auto acknowledged = record(2, alarm::AlarmTransitionKind::Acknowledged);
    QVERIFY(alarm::validateAlarmTransition(acknowledged.rule, acknowledged.transition));
    QVERIFY(alarm::matchesAlarmTransitionQuery(request, acknowledged));
    request.timeBasis = alarm::AlarmHistoryTimeBasis::Received;
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, acknowledged));
    request.from = {50, 123456789}; request.through = {50, 123456790};
    QVERIFY(alarm::matchesAlarmTransitionQuery(request, acknowledged));
    request.kind = alarm::AlarmTransitionKind::Recovered;
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, acknowledged));
    request.kind = alarm::AlarmTransitionKind::Acknowledged;
    QVERIFY(alarm::matchesAlarmTransitionQuery(request, acknowledged));
    request.timeBasis = alarm::AlarmHistoryTimeBasis::Processed;
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, acknowledged));
}

void AlarmTransitionQueryTest::retainedRulesAndHalfOpenNanosecondBounds()
{
    auto request = query(); request.from.nanos = 42; request.through = {100, 44};
    const auto old = record(1, alarm::AlarmTransitionKind::Activated, {50, 0}, {100, 42},
        QStringLiteral("retained-revision"));
    const auto sameTime = record(2, alarm::AlarmTransitionKind::Recovered, {50, 0}, {100, 42});
    QVERIFY(alarm::matchesAlarmTransitionQuery(request, old));
    QVERIFY(alarm::matchesAlarmTransitionQuery(request, sameTime));
    QVERIFY(alarm::validateAlarmTransitionPage(request, page({old, sameTime})));
    auto after = old; after.transition.processedTime.nanos = 44;
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, after));
    after.transition.processedTime.nanos = 41;
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, after));
    request.configRevision = old.rule.configRevision;
    QVERIFY(alarm::matchesAlarmTransitionQuery(request, old));
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, sameTime));
    request.ruleId = QStringLiteral("other-rule");
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, old));
    request.ruleId = old.rule.ruleId; request.afterOrdinal = 1;
    QVERIFY(!alarm::matchesAlarmTransitionQuery(request, old));
}

void AlarmTransitionQueryTest::emptyFilteredPagesHaveSafeContinuations()
{
    auto request = query(); request.afterOrdinal = 12;
    alarm::AlarmTransitionPage result; result.scannedThroughOrdinal = 12;
    QVERIFY(alarm::validateAlarmTransitionPage(request, result));
    result.scannedCount = 8; result.scannedThroughOrdinal = 36; result.nextAfterOrdinal = 36;
    QVERIFY(alarm::validateAlarmTransitionPage(request, result));
    const auto encoded = alarm::encodeAlarmTransitionHistoryJson(request, result);
    QVERIFY(encoded["events"].toArray().isEmpty()); QCOMPARE(encoded["nextAfterOrdinal"].toString(), QStringLiteral("36"));
    result.nextAfterOrdinal = 35; QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result.nextAfterOrdinal = 36; result.scannedCount = 0;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result.nextAfterOrdinal.reset(); result.scannedThroughOrdinal = 12;
    QVERIFY(alarm::validateAlarmTransitionPage(request, result));
    result.scannedCount = -1; QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result.scannedCount = 25; result.scannedThroughOrdinal = 36;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
}

void AlarmTransitionQueryTest::validatesOrderingScopeUniqueIdentityAndBudgets()
{
    auto request = query(); const auto first = record(1), second = record(3);
    auto result = page({first, second}); QVERIFY(alarm::validateAlarmTransitionPage(request, result));
    result.records.swapItemsAt(0, 1); QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.records[1].transition.transitionId = first.transition.transitionId;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.scannedCount = 1;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.scannedCount = alarm::MaximumAlarmHistoryScanRows + 1;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.scannedThroughOrdinal = 2;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.scannedThroughOrdinal = std::numeric_limits<quint64>::max();
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.records[1].rule.pointId = QStringLiteral("other-point");
    result.records[1].transition.pointId = result.records[1].rule.pointId;
    result.records[1].transition.point.pointId = result.records[1].rule.pointId;
    QVERIFY(alarm::validateAlarmTransition(result.records[1].rule, result.records[1].transition));
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); result.records[0].transition.point.receivedTime.nanos = 1000000000;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    result = page({first, second}); request.limit = 1;
    QVERIFY(!alarm::validateAlarmTransitionPage(request, result));
    QVERIFY(alarm::encodeAlarmTransitionHistoryJson(request, result).isEmpty());
    request = query(); result = {};
    for (quint64 ordinal = 1; ordinal <= quint64(alarm::MaximumAlarmHistoryPageRows); ++ordinal)
        result.records.append(record(ordinal));
    result.scannedCount = alarm::MaximumAlarmHistoryScanRows;
    result.scannedThroughOrdinal = 400; result.nextAfterOrdinal = 400;
    QVERIFY(alarm::validateAlarmTransitionPage(request, result));
    const auto object = alarm::encodeAlarmTransitionHistoryJson(request, result);
    QVERIFY(!object.isEmpty());
    QVERIFY(QJsonDocument(object).toJson(QJsonDocument::Compact).size() <= alarm::MaximumAlarmHistoryReportBytes);
}

void AlarmTransitionQueryTest::serializationPreservesOriginalTypedEvidenceAndExactShape()
{
    auto event = record(19);
    event.rule.kind = alarm::AlarmConditionKind::QualityAbnormal;
    event.transition.point.quality.validity = realtime::Validity::Bad;
    event.transition.point.quality.raw->bits = std::numeric_limits<quint64>::max();
    event.transition.point.value = realtime::DecimalValue{std::numeric_limits<qint64>::min(), 9};
    auto request = query(); request.kind = alarm::AlarmTransitionKind::Activated;
    request.configRevision = event.rule.configRevision; request.ruleId = event.rule.ruleId;
    QVERIFY(alarm::validateAlarmTransition(event.rule, event.transition));
    const auto object = alarm::encodeAlarmTransitionHistoryJson(request, page({event}));
    QCOMPARE(keys(object), (QSet<QString>{"schemaVersion", "projectId", "pointId", "filters", "events",
        "scannedCount", "scannedThroughOrdinal", "nextAfterOrdinal", "ordering"}));
    QCOMPARE(object["schemaVersion"].toInt(), 1); QCOMPARE(object["ordering"].toString(), QStringLiteral("ordinal"));
    const auto filters = object["filters"].toObject();
    QCOMPARE(keys(filters), (QSet<QString>{"from", "through", "timeBasis", "configRevision", "ruleId",
        "transitionKind", "afterOrdinal", "limit"}));
    QCOMPARE(filters["timeBasis"].toString(), QStringLiteral("processed"));
    QCOMPARE(filters["transitionKind"].toString(), QStringLiteral("activated"));
    const auto row = object["events"].toArray().at(0).toObject();
    QCOMPARE(keys(row), (QSet<QString>{"ordinal", "rule", "transition"}));
    QCOMPARE(row["ordinal"].toString(), QStringLiteral("19"));
    QCOMPARE(row["rule"].toObject(), QJsonDocument::fromJson(alarm::encodeAlarmRule(event.rule)).object());
    const auto transition = row["transition"].toObject();
    QCOMPARE(transition, alarm::encodeAlarmTransitionJson(event)["transition"].toObject());
    const auto point = transition["point"].toObject();
    const auto value = point["value"].toObject();
    QCOMPARE(value["kind"].toString(), QStringLiteral("decimal"));
    QCOMPARE(value["coefficient"].toString(), QString::number(std::numeric_limits<qint64>::min()));
    QCOMPARE(value["scale"].toInt(), 9);
    QCOMPARE(point["quality"].toObject()["raw"].toObject()["bits"].toString(),
        QString::number(std::numeric_limits<quint64>::max()));
    QCOMPARE(point["sourceTime"].toObject()["trust"].toString(), QStringLiteral("untrusted"));
    QCOMPARE(point["sourceTime"].toObject()["nanos"].toInt(), 987654321);
    QCOMPARE(point["receivedTime"].toObject()["seconds"].toString(), QStringLiteral("50"));
    QCOMPARE(transition["processedTime"].toObject()["seconds"].toString(), QStringLiteral("100"));
    request = query(); const auto defaults = alarm::encodeAlarmTransitionHistoryJson(request, page({record(1)}))["filters"].toObject();
    QVERIFY(defaults["configRevision"].isNull()); QVERIFY(defaults["ruleId"].isNull()); QVERIFY(defaults["transitionKind"].isNull());
}

QTEST_GUILESS_MAIN(AlarmTransitionQueryTest)
#include "test_alarm_transition_query.moc"
