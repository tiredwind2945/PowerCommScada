#pragma once

#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/realtime/PartitionedPointStore.h"

#include <QJsonObject>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::diagnostics {

inline constexpr qsizetype MaximumDiagnosticSources = 64;

struct PublishedPointSource {
    QString nodeId;
    QString channelId;
    QString channelName;
    QString bindingId;
    bool enabled = false;
};

// A projection from the authoritative published configuration, never a draft
// or a source identity inferred from the observed point value.
struct PublishedPointConfiguration {
    QString projectId;
    QString pointId;
    QString publishedRevision;
    QString name;
    QString unit;
    QString valueKind;
    QVector<PublishedPointSource> sources;
};

enum class PointDiagnosticsOutcome { Success, InvalidRequest, NotFound, Unavailable, InvalidData };
struct PointConfigurationResult {
    PointDiagnosticsOutcome outcome = PointDiagnosticsOutcome::Unavailable;
    std::optional<PublishedPointConfiguration> configuration;
};

// The adapter copies connection state on the thread owning the connection.
// An adapter failure must set available=false; it is never reported as offline.
struct RuntimeObservation {
    bool available = true;
    bool nodeOnline = false;
    bool projectRegistered = false;
    QString expectedRevision;
    // The Hello declaration for this connection, not a live device query.
    QString reportedRevision;
    quint64 authenticatedSessionEpoch = 0;
    std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot;
    std::shared_ptr<const realtime::PartitionedPointStore> partitionedStore;
    bool partitionedMode = false;
};

enum class PointDiagnosticAvailability { NoObservation, Offline, AwaitingSync, Current, Stale };
enum class PointDiagnosticSourceStatus { Missing, Disabled, Ambiguous, Enabled };

// This read model contains the queried point only. Other points and the full
// partition source-generation map are never returned to the caller.
struct DiagnosticPointSnapshot {
    QString configRevision;
    QString instanceId;
    QString streamId;
    QString snapshotId;
    quint64 sessionEpoch = 0;
    quint64 nextSequence = 0;
    realtime::PartitionAvailability availability = realtime::PartitionAvailability::Stale;
    std::optional<quint64> expectedSourceGeneration;
    std::optional<realtime::PointState> point;
};
struct DiagnosticRuntime {
    QString nodeId;
    bool nodeOnline = false;
    bool projectRegistered = false;
    QString expectedRevision;
    QString reportedRevision;
    quint64 authenticatedSessionEpoch = 0;
    std::optional<DiagnosticPointSnapshot> snapshot;
};
struct PointDiagnosticsReport {
    PublishedPointConfiguration published;
    PointDiagnosticSourceStatus sourceStatus = PointDiagnosticSourceStatus::Missing;
    PointDiagnosticAvailability availability = PointDiagnosticAvailability::NoObservation;
    QStringList issues;
    std::optional<DiagnosticRuntime> runtime;
};
struct PointDiagnosticsResult {
    PointDiagnosticsOutcome outcome = PointDiagnosticsOutcome::Unavailable;
    std::optional<PointDiagnosticsReport> report;
    bool succeeded() const { return outcome == PointDiagnosticsOutcome::Success && report.has_value(); }
};

class PointDiagnosticsService final {
public:
    using PublishedLoader = std::function<PointConfigurationResult(QStringView projectId, QStringView pointId)>;
    using RuntimeProvider = std::function<RuntimeObservation(QStringView projectId, QStringView nodeId)>;

    PointDiagnosticsService(PublishedLoader published, RuntimeProvider runtime);
    PointDiagnosticsResult query(QStringView projectId, QStringView pointId) const;

private:
    PublishedLoader m_published;
    RuntimeProvider m_runtime;
};

bool isDiagnosticIdentifier(QStringView value);
QString diagnosticAvailabilityName(PointDiagnosticAvailability value);
QString diagnosticSourceStatusName(PointDiagnosticSourceStatus value);
QJsonObject pointDiagnosticsReportToJson(const PointDiagnosticsReport &report);

} // namespace powercommscada::diagnostics
