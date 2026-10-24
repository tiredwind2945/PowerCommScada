#include "powercommscada/alarm/AlarmTransitionQuery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <limits>

namespace powercommscada::alarm {
namespace {
bool id(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
bool before(realtime::UtcInstant left, realtime::UtcInstant right)
{
    return left.seconds < right.seconds
        || (left.seconds == right.seconds && left.nanos < right.nanos);
}
QString kindName(AlarmTransitionKind kind)
{
    switch (kind) {
    case AlarmTransitionKind::Activated: return QStringLiteral("activated");
    case AlarmTransitionKind::Recovered: return QStringLiteral("recovered");
    case AlarmTransitionKind::Acknowledged: return QStringLiteral("acknowledged");
    }
    return {};
}
QJsonObject instant(realtime::UtcInstant time)
{
    return {{QStringLiteral("seconds"), QString::number(time.seconds)},
            {QStringLiteral("nanos"), int(time.nanos)}};
}
}

bool validateAlarmTransitionQuery(const AlarmTransitionQuery &query)
{
    if (!id(query.projectId) || !id(query.pointId)
        || (!query.configRevision.isEmpty() && !id(query.configRevision))
        || (!query.ruleId.isEmpty() && !id(query.ruleId))
        || query.from.nanos >= 1000000000 || query.through.nanos >= 1000000000
        || !before(query.from, query.through)
        || query.afterOrdinal == std::numeric_limits<quint64>::max()
        || query.limit < 1 || query.limit > MaximumAlarmHistoryPageRows
        || (query.timeBasis != AlarmHistoryTimeBasis::Processed
            && query.timeBasis != AlarmHistoryTimeBasis::Received)
        || (query.kind && kindName(*query.kind).isEmpty())) return false;

    // The ordered signed timestamps may still span more than QINT64_MAX
    // seconds. Unsigned subtraction represents their exact nonnegative gap
    // without overflowing signed arithmetic, including MIN -> MAX.
    const quint64 seconds = quint64(query.through.seconds) - quint64(query.from.seconds);
    const auto maximum = quint64(MaximumAlarmHistoryWindowSeconds);
    return seconds < maximum
        || (seconds == maximum && query.through.nanos <= query.from.nanos);
}

bool matchesAlarmTransitionQuery(const AlarmTransitionQuery &query,
                                 const AlarmTransitionRecord &record)
{
    if (!validateAlarmTransitionQuery(query) || !record.ordinal
        || record.ordinal <= query.afterOrdinal
        || record.ordinal == std::numeric_limits<quint64>::max()
        || !validateAlarmTransition(record.rule, record.transition)
        || record.rule.projectId != query.projectId || record.rule.pointId != query.pointId
        || (!query.configRevision.isEmpty() && record.rule.configRevision != query.configRevision)
        || (!query.ruleId.isEmpty() && record.rule.ruleId != query.ruleId)
        || (query.kind && record.transition.kind != *query.kind)) return false;
    auto received=record.transition.connection?record.transition.connection->observedTime:record.transition.point.receivedTime;
    if(record.transition.composite)evaluateAlarmCompositeEvidence(record.rule,*record.transition.composite,record.transition.identity,record.transition.sequence,nullptr,&received);
    const auto time = query.timeBasis == AlarmHistoryTimeBasis::Processed
        ? record.transition.processedTime : received;
    return !before(time, query.from) && before(time, query.through);
}

bool validateAlarmTransitionPage(const AlarmTransitionQuery &query,
                                const AlarmTransitionPage &page)
{
    if (!validateAlarmTransitionQuery(query) || page.records.size() > query.limit
        || page.scannedCount < page.records.size()
        || page.scannedCount > MaximumAlarmHistoryScanRows
        || page.scannedThroughOrdinal == std::numeric_limits<quint64>::max()) return false;
    if (!page.scannedCount) {
        if (page.scannedThroughOrdinal != query.afterOrdinal || page.nextAfterOrdinal) return false;
    } else if (page.scannedThroughOrdinal <= query.afterOrdinal
        || quint64(page.scannedCount) > page.scannedThroughOrdinal - query.afterOrdinal) return false;
    if (page.nextAfterOrdinal && (*page.nextAfterOrdinal != page.scannedThroughOrdinal
        || *page.nextAfterOrdinal <= query.afterOrdinal)) return false;

    QSet<QString> transitionIds;
    quint64 previous = query.afterOrdinal;
    qsizetype returnedInputBytes = 0;
    for (const auto &record : page.records) {
        if (record.ordinal <= previous || record.ordinal > page.scannedThroughOrdinal
            || transitionIds.contains(record.transition.transitionId)
            || !matchesAlarmTransitionQuery(query, record)) return false;
        // Runtime persistence stores the ordinal separately; the immutable
        // canonical JSON therefore contains ordinal=0, even after it is read.
        auto stored = record; stored.ordinal = 0;
        const auto encoded = encodeAlarmTransitionRecord(stored);
        if (encoded.isEmpty() || encoded.size() > MaximumAlarmHistoryInputBytes - returnedInputBytes) return false;
        returnedInputBytes += encoded.size();
        previous = record.ordinal;
        transitionIds.insert(record.transition.transitionId);
    }
    return true;
}

QJsonObject encodeAlarmTransitionHistoryJson(const AlarmTransitionQuery &query,
                                           const AlarmTransitionPage &page)
{
    if (!validateAlarmTransitionPage(query, page)) return {};
    QJsonArray events;
    for (const auto &record : page.records) {
        auto row = encodeAlarmTransitionJson(record);
        row.insert(QStringLiteral("rule"), QJsonDocument::fromJson(encodeAlarmRule(record.rule)).object());
        events.append(row);
    }
    const QJsonObject filters{
        {QStringLiteral("from"), instant(query.from)},
        {QStringLiteral("through"), instant(query.through)},
        {QStringLiteral("timeBasis"), query.timeBasis == AlarmHistoryTimeBasis::Processed
            ? QStringLiteral("processed") : QStringLiteral("received")},
        {QStringLiteral("configRevision"), query.configRevision.isEmpty()
            ? QJsonValue(QJsonValue::Null) : QJsonValue(query.configRevision)},
        {QStringLiteral("ruleId"), query.ruleId.isEmpty()
            ? QJsonValue(QJsonValue::Null) : QJsonValue(query.ruleId)},
        {QStringLiteral("transitionKind"), query.kind
            ? QJsonValue(kindName(*query.kind)) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("afterOrdinal"), QString::number(query.afterOrdinal)},
        {QStringLiteral("limit"), int(query.limit)}};
    const QJsonObject object{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("projectId"), query.projectId},
        {QStringLiteral("pointId"), query.pointId},
        {QStringLiteral("filters"), filters},
        {QStringLiteral("events"), events},
        {QStringLiteral("scannedCount"), int(page.scannedCount)},
        {QStringLiteral("scannedThroughOrdinal"), QString::number(page.scannedThroughOrdinal)},
        {QStringLiteral("nextAfterOrdinal"), page.nextAfterOrdinal
            ? QJsonValue(QString::number(*page.nextAfterOrdinal)) : QJsonValue(QJsonValue::Null)},
        {QStringLiteral("ordering"), QStringLiteral("ordinal")}};
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size() <= MaximumAlarmHistoryReportBytes
        ? object : QJsonObject{};
}

QJsonObject encodeAlarmTransitionSnapshotJson(const AlarmTransitionQuery &query,
                                             const AlarmTransitionSnapshot &snapshot)
{
    if (!validateAlarmTransitionQuery(query) || query.afterOrdinal != 0
        || query.limit != MaximumAlarmHistoryPageRows || snapshot.pages.isEmpty()
        || snapshot.pages.size() > MaximumAlarmExportPages) return {};
    auto cursor = query;
    QJsonArray pages;
    QSet<QString> ids;
    qsizetype records = 0, scanned = 0, bytes = 1024;
    for (qsizetype i = 0; i < snapshot.pages.size(); ++i) {
        const auto &page = snapshot.pages[i];
        if (page.nextAfterOrdinal.has_value() != (i + 1 < snapshot.pages.size())) return {};
        auto object = encodeAlarmTransitionHistoryJson(cursor, page);
        if (object.isEmpty()) return {};
        bytes += QJsonDocument(object).toJson(QJsonDocument::Compact).size() + 1;
        if (bytes > MaximumAlarmExportBytes) return {};
        for (const auto &record : page.records) {
            if (ids.contains(record.transition.transitionId)) return {};
            ids.insert(record.transition.transitionId);
        }
        records += page.records.size(); scanned += page.scannedCount;
        pages.append(object);
        if (page.nextAfterOrdinal) cursor.afterOrdinal = *page.nextAfterOrdinal;
    }
    return {{"schemaVersion", 2}, {"projectId", query.projectId}, {"pointId", query.pointId},
        {"consistency", "databaseSnapshot"}, {"complete", true},
        {"recordCount", int(records)}, {"scannedCount", int(scanned)}, {"pages", pages}};
}

} // namespace powercommscada::alarm
