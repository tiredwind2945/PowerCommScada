#include "powercommscada/diagnostics/PointDiagnostics.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

namespace powercommscada::diagnostics {
namespace {
PointDiagnosticsResult failed(PointDiagnosticsOutcome outcome)
{
    return {outcome, std::nullopt};
}

bool optionalIdentifier(const QString &value)
{
    return value.isEmpty() || isDiagnosticIdentifier(value);
}

bool validConfiguration(const PublishedPointConfiguration &configuration,
                        QStringView projectId, QStringView pointId)
{
    if (configuration.projectId != projectId || configuration.pointId != pointId
        || !optionalIdentifier(configuration.publishedRevision)
        || configuration.name.size() > 1024 || configuration.unit.size() > 128
        || configuration.valueKind.size() > 64
        || configuration.sources.size() > MaximumDiagnosticSources)
        return false;
    QSet<QString> identities;
    for (const auto &source : configuration.sources) {
        if (!isDiagnosticIdentifier(source.nodeId) || !isDiagnosticIdentifier(source.channelId)
            || !isDiagnosticIdentifier(source.bindingId) || source.channelName.size() > 1024)
            return false;
        const auto identity = QString::fromLatin1(QJsonDocument(QJsonArray{
            source.nodeId, source.channelId, source.bindingId}).toJson(QJsonDocument::Compact));
        if (identities.contains(identity)) return false;
        identities.insert(identity);
    }
    return true;
}

bool validPointMetadata(const realtime::PointState &point, QStringView pointId)
{
    const auto validity = static_cast<int>(point.quality.validity);
    const auto freshness = static_cast<int>(point.quality.freshness);
    if (point.pointId != pointId || !isDiagnosticIdentifier(point.bindingId)
        || !isDiagnosticIdentifier(point.channelId) || point.receivedTime.nanos >= 1000000000
        || validity < 0 || validity > static_cast<int>(realtime::Validity::Bad)
        || freshness < 0 || freshness > static_cast<int>(realtime::Freshness::Unknown))
        return false;
    if (point.sourceTime) {
        const auto precision = static_cast<int>(point.sourceTime->precision);
        if (point.sourceTime->instant.nanos >= 1000000000 || precision < 0
            || precision > static_cast<int>(realtime::TimePrecision::Unknown)) return false;
        const auto nanos = point.sourceTime->instant.nanos;
        if ((point.sourceTime->precision == realtime::TimePrecision::Second && nanos != 0)
            || (point.sourceTime->precision == realtime::TimePrecision::Millisecond && nanos % 1000000 != 0)
            || (point.sourceTime->precision == realtime::TimePrecision::Microsecond && nanos % 1000 != 0))
            return false;
    }
    return !point.quality.raw || isDiagnosticIdentifier(point.quality.raw->protocol);
}

QJsonValue nullable(const QString &value)
{
    return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value);
}

QJsonObject instantJson(const realtime::UtcInstant &instant)
{
    return {{QStringLiteral("seconds"), QString::number(instant.seconds)},
            {QStringLiteral("nanos"), static_cast<int>(instant.nanos)}};
}

// Diagnostic permissions do not grant point.read. Values are deliberately
// excluded from this serializer, including exact numeric/string values.
QJsonObject pointMetadataJson(const realtime::PointState &point)
{
    const char *validities[] = {"good", "suspect", "bad"};
    const char *freshnesses[] = {"fresh", "stale", "unknown"};
    const char *precisions[] = {"second", "millisecond", "microsecond", "nanosecond", "unknown"};
    QJsonObject quality{
        {QStringLiteral("validity"), QString::fromLatin1(validities[static_cast<int>(point.quality.validity)])},
        {QStringLiteral("freshness"), QString::fromLatin1(freshnesses[static_cast<int>(point.quality.freshness)])},
        {QStringLiteral("test"), point.quality.test},
        {QStringLiteral("substituted"), point.quality.substituted},
        {QStringLiteral("raw"), QJsonValue::Null}};
    if (point.quality.raw)
        quality.insert(QStringLiteral("raw"), QJsonObject{
            {QStringLiteral("protocol"), point.quality.raw->protocol},
            {QStringLiteral("bits"), QString::number(point.quality.raw->bits)}});
    QJsonValue sourceTime = QJsonValue::Null;
    if (point.sourceTime) {
        auto source = instantJson(point.sourceTime->instant);
        source.insert(QStringLiteral("precision"),
            QString::fromLatin1(precisions[static_cast<int>(point.sourceTime->precision)]));
        source.insert(QStringLiteral("trust"), point.sourceTime->trusted
            ? QStringLiteral("trusted") : QStringLiteral("untrusted"));
        sourceTime = source;
    }
    return {{QStringLiteral("pointId"), point.pointId},
            {QStringLiteral("bindingId"), point.bindingId},
            {QStringLiteral("channelId"), point.channelId},
            {QStringLiteral("sourceGeneration"), QString::number(point.sourceGeneration)},
            {QStringLiteral("quality"), quality},
            {QStringLiteral("sourceTime"), sourceTime},
            {QStringLiteral("receivedTime"), instantJson(point.receivedTime)}};
}
} // namespace

bool isDiagnosticIdentifier(QStringView value)
{
    if (value.isEmpty() || value.size() > 64) return false;
    const auto first = value.front().unicode();
    if (!((first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z')
          || (first >= '0' && first <= '9'))) return false;
    for (const auto character : value) {
        const auto code = character.unicode();
        if (!((code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z')
              || (code >= '0' && code <= '9') || code == '_' || code == '-'
              || code == '.' || code == ':')) return false;
    }
    return true;
}

QString diagnosticAvailabilityName(PointDiagnosticAvailability value)
{
    switch (value) {
    case PointDiagnosticAvailability::NoObservation: return QStringLiteral("no_observation");
    case PointDiagnosticAvailability::Offline: return QStringLiteral("offline");
    case PointDiagnosticAvailability::AwaitingSync: return QStringLiteral("awaiting_sync");
    case PointDiagnosticAvailability::Current: return QStringLiteral("current");
    case PointDiagnosticAvailability::Stale: return QStringLiteral("stale");
    }
    return {};
}

QString diagnosticSourceStatusName(PointDiagnosticSourceStatus value)
{
    switch (value) {
    case PointDiagnosticSourceStatus::Missing: return QStringLiteral("missing");
    case PointDiagnosticSourceStatus::Disabled: return QStringLiteral("disabled");
    case PointDiagnosticSourceStatus::Ambiguous: return QStringLiteral("ambiguous");
    case PointDiagnosticSourceStatus::Enabled: return QStringLiteral("enabled");
    }
    return {};
}

PointDiagnosticsService::PointDiagnosticsService(PublishedLoader published, RuntimeProvider runtime)
    : m_published(std::move(published)), m_runtime(std::move(runtime)) {}

PointDiagnosticsResult PointDiagnosticsService::query(QStringView projectId, QStringView pointId) const
{
    if (!isDiagnosticIdentifier(projectId) || !isDiagnosticIdentifier(pointId))
        return failed(PointDiagnosticsOutcome::InvalidRequest);
    if (!m_published) return failed(PointDiagnosticsOutcome::Unavailable);
    auto loaded = m_published(projectId, pointId);
    if (loaded.outcome != PointDiagnosticsOutcome::Success) return failed(loaded.outcome);
    if (!loaded.configuration || !validConfiguration(*loaded.configuration, projectId, pointId))
        return failed(PointDiagnosticsOutcome::InvalidData);

    PointDiagnosticsReport report;
    report.published = std::move(*loaded.configuration);
    const auto finish = [&report] {
        return PointDiagnosticsResult{PointDiagnosticsOutcome::Success, std::move(report)};
    };
    const PublishedPointSource *enabledSource = nullptr;
    qsizetype enabledSources = 0;
    for (const auto &source : report.published.sources)
        if (source.enabled) { enabledSource = &source; ++enabledSources; }
    if (enabledSources > 1) {
        report.sourceStatus = PointDiagnosticSourceStatus::Ambiguous;
        report.issues.append(QStringLiteral("ambiguous_source"));
    } else if (enabledSources == 1) {
        report.sourceStatus = PointDiagnosticSourceStatus::Enabled;
    } else if (!report.published.sources.isEmpty()) {
        report.sourceStatus = PointDiagnosticSourceStatus::Disabled;
        report.issues.append(QStringLiteral("disabled_source"));
    } else {
        report.issues.append(QStringLiteral("missing_source"));
    }
    if (report.published.publishedRevision.isEmpty()) {
        report.issues.append(QStringLiteral("no_published_revision"));
        return finish();
    }
    if (enabledSources != 1) return finish();
    if (!m_runtime) return failed(PointDiagnosticsOutcome::Unavailable);
    const auto observed = m_runtime(projectId, enabledSource->nodeId);
    if (!observed.available) return failed(PointDiagnosticsOutcome::Unavailable);
    if (!optionalIdentifier(observed.expectedRevision) || !optionalIdentifier(observed.reportedRevision))
        return failed(PointDiagnosticsOutcome::InvalidData);

    report.runtime = DiagnosticRuntime{enabledSource->nodeId, observed.nodeOnline,
        observed.projectRegistered, observed.expectedRevision, observed.reportedRevision,
        observed.authenticatedSessionEpoch, std::nullopt};
    report.availability = observed.nodeOnline ? PointDiagnosticAvailability::AwaitingSync
                                             : PointDiagnosticAvailability::Offline;
    if (!observed.nodeOnline) report.issues.append(QStringLiteral("node_offline"));
    bool contextMatches = observed.projectRegistered;
    if (observed.nodeOnline && !observed.projectRegistered)
        report.issues.append(QStringLiteral("project_not_registered"));
    // Expected/reported revisions belong to a live authenticated connection.
    // Offline adapters may return no connection metadata at all.
    if (observed.nodeOnline) {
        if (observed.expectedRevision != report.published.publishedRevision) {
            report.issues.append(QStringLiteral("expected_revision_mismatch"));
            contextMatches = false;
        }
        if (observed.reportedRevision != report.published.publishedRevision) {
            report.issues.append(QStringLiteral("reported_revision_mismatch"));
            contextMatches = false;
        }
    }
    // Only project the requested point from its immutable partition view; a
    // diagnostic read must not materialize the node's entire running model.
    std::optional<realtime::PointPartitionSnapshot> routedSnapshot;
    if (observed.partitionedStore) {
        if (observed.partitionedStore->projectId() != projectId
            || observed.partitionedStore->nodeId() != enabledSource->nodeId)
            return failed(PointDiagnosticsOutcome::InvalidData);
        const auto read = observed.partitionedStore->read({pointId.toString()}, 1);
        if (read && read->points.size() == 1 && read->points.first().view) {
            const auto &entry = read->points.first();
            routedSnapshot.emplace();
            routedSnapshot->identity = entry.view.identity();
            routedSnapshot->snapshotId = entry.view.snapshotId();
            routedSnapshot->sessionEpoch = entry.view.sessionEpoch();
            routedSnapshot->nextSequence = entry.view.nextSequence();
            routedSnapshot->availability = entry.view.availability();
            const auto generation = entry.view.sourceGenerations().constFind(enabledSource->bindingId);
            if (generation != entry.view.sourceGenerations().cend())
                routedSnapshot->sourceGenerations.insert(enabledSource->bindingId, *generation);
            if (entry.value) routedSnapshot->points.insert(entry.pointId, *entry.value);
        }
    }
    const auto *selected = (observed.partitionedMode || observed.partitionedStore)
        ? (routedSnapshot ? &*routedSnapshot : nullptr) : observed.snapshot.get();
    if (!selected) {
        report.issues.append(observed.nodeOnline ? QStringLiteral("awaiting_sync")
                                                : QStringLiteral("no_observation"));
        return finish();
    }
    const auto &snapshot = *selected;
    if (snapshot.identity.projectId != projectId || snapshot.identity.nodeId != enabledSource->nodeId
        || !isDiagnosticIdentifier(snapshot.identity.configRevision)
        || !isDiagnosticIdentifier(snapshot.identity.instanceId)
        || !isDiagnosticIdentifier(snapshot.identity.streamId)
        || !isDiagnosticIdentifier(snapshot.snapshotId)
        || (snapshot.availability != realtime::PartitionAvailability::Current
            && snapshot.availability != realtime::PartitionAvailability::Stale))
        return failed(PointDiagnosticsOutcome::InvalidData);
    DiagnosticPointSnapshot projected{snapshot.identity.configRevision, snapshot.identity.instanceId,
        snapshot.identity.streamId, snapshot.snapshotId, snapshot.sessionEpoch, snapshot.nextSequence,
        snapshot.availability, std::nullopt, std::nullopt};
    const auto generation = snapshot.sourceGenerations.constFind(enabledSource->bindingId);
    if (generation != snapshot.sourceGenerations.cend()) projected.expectedSourceGeneration = *generation;
    if (snapshot.identity.configRevision != report.published.publishedRevision) {
        report.issues.append(QStringLiteral("snapshot_revision_mismatch"));
        contextMatches = false;
    }
    if (observed.nodeOnline && (snapshot.sessionEpoch == 0 || observed.authenticatedSessionEpoch == 0
                               || snapshot.sessionEpoch != observed.authenticatedSessionEpoch)) {
        report.issues.append(QStringLiteral("session_epoch_mismatch"));
        contextMatches = false;
    }
    if (snapshot.availability == realtime::PartitionAvailability::Stale)
        report.issues.append(QStringLiteral("stale_observation"));
    const auto point = snapshot.points.constFind(pointId.toString());
    if (point == snapshot.points.cend()) {
        report.issues.append(QStringLiteral("point_missing"));
        report.runtime->snapshot = std::move(projected);
        return finish();
    }
    if (!validPointMetadata(*point, pointId)) return failed(PointDiagnosticsOutcome::InvalidData);
    projected.point = *point;
    if (point->bindingId != enabledSource->bindingId) {
        report.issues.append(QStringLiteral("binding_mismatch"));
        contextMatches = false;
    }
    if (point->channelId != enabledSource->channelId) {
        report.issues.append(QStringLiteral("channel_mismatch"));
        contextMatches = false;
    }
    if (!projected.expectedSourceGeneration || *projected.expectedSourceGeneration == 0
        || point->sourceGeneration == 0 || point->sourceGeneration != *projected.expectedSourceGeneration) {
        report.issues.append(QStringLiteral("source_generation_mismatch"));
        contextMatches = false;
    }
    if (point->quality.freshness == realtime::Freshness::Stale)
        report.issues.append(QStringLiteral("quality_stale"));
    else if (point->quality.freshness == realtime::Freshness::Unknown)
        report.issues.append(QStringLiteral("quality_unknown"));
    if (observed.nodeOnline && contextMatches) {
        report.availability = snapshot.availability == realtime::PartitionAvailability::Current
            && point->quality.freshness == realtime::Freshness::Fresh
            ? PointDiagnosticAvailability::Current : PointDiagnosticAvailability::Stale;
    }
    report.runtime->snapshot = std::move(projected);
    return finish();
}

QJsonObject pointDiagnosticsReportToJson(const PointDiagnosticsReport &report)
{
    QJsonArray sources;
    for (const auto &source : report.published.sources)
        sources.append(QJsonObject{{QStringLiteral("nodeId"), source.nodeId},
            {QStringLiteral("channelId"), source.channelId}, {QStringLiteral("channelName"), source.channelName},
            {QStringLiteral("bindingId"), source.bindingId}, {QStringLiteral("enabled"), source.enabled}});
    QJsonObject published{{QStringLiteral("revisionId"), nullable(report.published.publishedRevision)},
        {QStringLiteral("name"), report.published.name}, {QStringLiteral("unit"), report.published.unit},
        {QStringLiteral("valueKind"), report.published.valueKind},
        {QStringLiteral("sourceStatus"), diagnosticSourceStatusName(report.sourceStatus)},
        {QStringLiteral("sources"), sources}};
    QJsonValue runtime = QJsonValue::Null;
    if (report.runtime) {
        const auto &observation = *report.runtime;
        QJsonValue snapshotJson = QJsonValue::Null;
        if (observation.snapshot) {
            const auto &snapshot = *observation.snapshot;
            snapshotJson = QJsonObject{
                {QStringLiteral("configRevision"), snapshot.configRevision},
                {QStringLiteral("instanceId"), snapshot.instanceId}, {QStringLiteral("streamId"), snapshot.streamId},
                {QStringLiteral("snapshotId"), snapshot.snapshotId},
                {QStringLiteral("sessionEpoch"), QString::number(snapshot.sessionEpoch)},
                {QStringLiteral("nextSequence"), QString::number(snapshot.nextSequence)},
                {QStringLiteral("availability"), snapshot.availability == realtime::PartitionAvailability::Current
                    ? QStringLiteral("current") : QStringLiteral("stale")},
                {QStringLiteral("expectedSourceGeneration"), snapshot.expectedSourceGeneration
                    ? QJsonValue(QString::number(*snapshot.expectedSourceGeneration)) : QJsonValue(QJsonValue::Null)},
                {QStringLiteral("point"), snapshot.point ? QJsonValue(pointMetadataJson(*snapshot.point))
                                                        : QJsonValue(QJsonValue::Null)}};
        }
        runtime = QJsonObject{{QStringLiteral("nodeId"), observation.nodeId},
            {QStringLiteral("nodeOnline"), observation.nodeOnline},
            {QStringLiteral("projectRegistered"), observation.projectRegistered},
            {QStringLiteral("expectedRevision"), nullable(observation.expectedRevision)},
            {QStringLiteral("reportedRevision"), nullable(observation.reportedRevision)},
            {QStringLiteral("authenticatedSessionEpoch"), QString::number(observation.authenticatedSessionEpoch)},
            {QStringLiteral("snapshot"), snapshotJson}};
    }
    return {{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("projectId"), report.published.projectId},
        {QStringLiteral("pointId"), report.published.pointId}, {QStringLiteral("published"), published},
        {QStringLiteral("availability"), diagnosticAvailabilityName(report.availability)},
        {QStringLiteral("issues"), QJsonArray::fromStringList(report.issues)}, {QStringLiteral("runtime"), runtime}};
}
} // namespace powercommscada::diagnostics
