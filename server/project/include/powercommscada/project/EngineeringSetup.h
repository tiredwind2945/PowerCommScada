#pragma once

#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/screens/ScreenScene.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QList>

namespace powercommscada::project {

inline constexpr qsizetype MaximumEngineeringSetupBytes = 192 * 1024 * 1024 - 4096;
inline constexpr qsizetype MaximumEngineeringFileBytes = 2 * 1024 * 1024;
inline constexpr qsizetype MaximumEngineeringRawBytes = 8 * 1024 * 1024;
inline constexpr qsizetype MaximumEngineeringPdfBytes = 128 * 1024 * 1024;
inline constexpr qsizetype MaximumEngineeringRows = 2000;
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
struct EngineeringSnapshot {
    Project project;
    ProjectRevision revision;
    EngineeringSetupRecord setup;
    QList<Channel> channels;
    QList<LogicalPoint> points;
    equipment::EquipmentDirectoryRecord directory;
    QList<screens::ScreenSceneRecord> screens;
};
struct EngineeringProjection {
    QList<Channel> channels;
    QList<LogicalPoint> points;
    equipment::EquipmentDirectory directory;
    QList<screens::ScreenSceneRecord> screens;
    QJsonObject generated;
};
struct EngineeringPlan {
    QJsonObject report;
    QByteArray sha256;
    EngineeringProjection projection;
    bool ready = false;
};

QJsonObject emptyEngineeringSetup(QStringView projectId, QStringView scheme);
bool decodeEngineeringSetup(QByteArrayView, QJsonObject *, QString *error = nullptr);
bool validateEngineeringGenerated(QStringView projectId,QStringView scheme,const QJsonObject &,QString *error = nullptr);
bool validateEngineeringSetupRecord(const EngineeringSetupRecord &, QString *error = nullptr);
bool validateEngineeringOperationRecord(const EngineeringOperationRecord &, QString *error = nullptr);
QJsonObject engineeringSetupSummary(const EngineeringSetupRecord &);
QJsonObject engineeringEditableSetup(const QJsonObject &);
QByteArray engineeringDigest(const QJsonObject &);
QByteArray auxiliaryStructureDigest(const QJsonObject &);
bool completeAuxiliaryRuntime(const EngineeringSnapshot &, const QJsonObject &input,
    const QJsonArray &records, const QStringList &nodes, EngineeringProjection *, QJsonArray *issues);
EngineeringPlan planEngineeringSetup(const EngineeringSnapshot &, const QStringList &defaultNodeIds = {});
// PDF evidence is supplied only by the server-owned, isolated reader.
EngineeringPlan planAuxiliaryStructure(const EngineeringSnapshot &, const QJsonArray &pdfDocuments,
    const QStringList &defaultNodeIds = {}, bool regenerateLayout = false);
bool completeAuxiliaryLayout(const EngineeringSnapshot &,const QJsonObject &,const QJsonArray &,EngineeringProjection *,QJsonArray *);

} // namespace powercommscada::project
