#pragma once

#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/control/Control.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/screens/ScreenScene.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <optional>

namespace powercommscada::project {

inline constexpr qsizetype MaximumEngineeringSetupBytes = 192 * 1024 * 1024 - 4096;
inline constexpr qsizetype MaximumEngineeringFileBytes = 2 * 1024 * 1024;
inline constexpr qsizetype MaximumEngineeringRawBytes = 8 * 1024 * 1024;
inline constexpr qsizetype MaximumForwardEngineeringRawBytes = 40 * 1024 * 1024;
inline constexpr qsizetype MaximumEngineeringPdfBytes = 128 * 1024 * 1024;
// Auxiliary and central retain their existing budgets; forward supports 200,000 rows.
inline constexpr qsizetype MaximumEngineeringRows = 40000;
inline constexpr qsizetype MaximumCentralEngineeringRows = 100000;
inline constexpr qsizetype MaximumForwardEngineeringRows = 200000;
inline constexpr qsizetype MaximumEngineeringFileRows = 10000;
inline qsizetype engineeringQuickRowLimit(QStringView scheme) {
    return scheme == u"central" ? MaximumCentralEngineeringRows
        : scheme == u"forward" ? MaximumForwardEngineeringRows : MaximumEngineeringRows;
}
inline constexpr auto EngineeringTemplateVersion = "auxiliary-monitor.v1";

struct EngineeringSetupRecord {
    QString projectId, revisionId;
    quint64 rowVersion = 0;
    QByteArray setupJson;
};
struct EngineeringOperationRecord {
    QString projectId, revisionId, operationId, actorUserId, action;
    QByteArray requestSha256;
    quint64 setupRowVersion = 0, revisionRowVersion = 0;
    QDateTime createdAtUtc;
};
// Input edits need versioned provenance, not a materialized runtime model.
struct EngineeringInputState {
    Project project;
    ProjectRevision revision;
    EngineeringSetupRecord setup;
    qsizetype channelCount=0, pointCount=0, screenCount=0;
};
struct EngineeringSnapshot : EngineeringInputState {
    QList<Channel> channels;
    QList<LogicalPoint> points;
    equipment::EquipmentDirectoryRecord directory;
    QList<screens::ScreenSceneRecord> screens;
};
struct EngineeringProjection {
    // Internal-only: location generation writes scenes and skips acquisition rows.
    // It may write the directory in the same transaction to assign matched rooms.
    bool locationsOnly = false;
    bool locationRoomsChanged = false;
    QList<Channel> channels;
    QList<LogicalPoint> points;
    equipment::EquipmentDirectory directory;
    QList<screens::ScreenSceneRecord> screens;
    QJsonObject generated;
    QVector<control::ControlTarget> importedControls;
};
struct EngineeringPlan {
    QJsonObject report;
    QByteArray sha256;
    EngineeringProjection projection;
    bool ready = false;
};

// One stateless acquisition-file check for all businesses and the local importer.
// Connection, equipment layout and publication are checked separately against
// the saved project. The projection remains an in-memory import candidate.
EngineeringPlan planEngineeringPointFile(const QJsonObject &file, QStringView channelId, QString *error = nullptr);
QJsonObject engineeringPointFileCheck(const EngineeringPlan &, const QJsonObject &file, QStringView channelId);

bool auxiliarySiteReferences(const QJsonObject &sites,const equipment::EquipmentDirectory &directory);
bool validateStationInfo(const QJsonObject &, QString *error = nullptr);
QJsonObject emptyEngineeringSetup(QStringView projectId, QStringView scheme);
bool decodeEngineeringSetup(QByteArrayView, QJsonObject *, QString *error = nullptr);
bool validateEngineeringGenerated(QStringView projectId,QStringView scheme,const QJsonObject &,QString *error = nullptr);
bool validateEngineeringSetupRecord(const EngineeringSetupRecord &, QString *error = nullptr);
bool validateEngineeringOperationRecord(const EngineeringOperationRecord &, QString *error = nullptr);
QJsonObject engineeringSetupSummary(const EngineeringSetupRecord &);
// Pure projection of fully validated exact input bytes. Current authorization,
// active revision and row versions must still be checked by each caller.
struct EngineeringSetupReadProjection {
    QJsonObject summary;
    bool generationInputCurrent=false;
    quint64 generatedRevisionRowVersion=0;
};
struct EngineeringSetupReadCacheMetrics {
    quint64 entries=0, chargedBytes=0, hits=0, misses=0, evictions=0;
};
inline constexpr quint64 MaximumEngineeringSetupReadCacheEntries=32;
inline constexpr quint64 MaximumEngineeringSetupReadCacheBytes=8*1024*1024;
std::optional<EngineeringSetupReadProjection> engineeringSetupReadProjection(const EngineeringSetupRecord &);
EngineeringSetupReadCacheMetrics engineeringSetupReadCacheMetrics();
QJsonObject engineeringEditableSetup(const QJsonObject &);
QByteArray engineeringDigest(const QJsonObject &);
// Structural fingerprint used by engineering package reference rewriting.
QByteArray engineeringStructureDigest(const QJsonObject &);
// Shared recognition for imported points and existing-point previews in all businesses.
std::optional<SinglePointStateSemantics> engineeringStateDefault(const QString &name, LogicalPointType, const QJsonObject &setup);
QJsonValue engineeringStateDefaultCandidate(const LogicalPoint &, const QJsonObject &setup);
// LocalPointImport supplies validated points, source order and diagnostics to
// the local adapter; its generated baseline is not a publication artifact.
// PointFileCheck returns only diagnostics and samples for an isolated forward
// input. It never produces a plan digest or a publishable projection. Inputs
// with an existing model/baseline fall back to normal Automatic planning.
enum class EngineeringPlanDetail { Full, Generation, Automatic, LocalPointImport, PointFileCheck };
EngineeringPlan planEngineeringSetup(const EngineeringSnapshot &, const QStringList &defaultNodeIds = {},
                                     EngineeringPlanDetail detail = EngineeringPlanDetail::Full);
int engineeringSourceLimit(QStringView scheme);
int engineeringPointFileLimit(QStringView scheme);

} // namespace powercommscada::project
