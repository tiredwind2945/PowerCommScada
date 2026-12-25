#pragma once

#include "powercommscada/identity/audit/AuditContext.h"

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

namespace powercommscada::equipment { struct EquipmentDirectory; }

namespace powercommscada::screens {

inline constexpr qsizetype MaximumScreenSceneBytes = 2 * 1024 * 1024;
inline constexpr qsizetype MaximumScreenResourceBytes = 512 * 1024;
inline constexpr qsizetype MaximumScreenElements = 2000;
inline constexpr qsizetype MaximumOrdinaryScreenPoints = 256;
inline constexpr qsizetype MaximumScreenComponentTemplates = 32;
inline constexpr qsizetype MaximumScreenComponentElements = 200;
inline constexpr qsizetype MaximumRevisionScreens = 100;
inline constexpr qsizetype MaximumScreenListBytes = 16 * 1024 * 1024;

/// The same versioned scene is used by draft editing and published monitoring.
/// Resource bytes are part of the record, never a browser supplied URL.
struct ScreenSceneRecord
{
    QString projectId;
    QString revisionId;
    QString screenId;
    quint64 rowVersion = 1;
    QByteArray sceneJson;
};

struct ScreenSaveResult
{
    ScreenSceneRecord screen;
    quint64 revisionRowVersion = 0;
};

struct ScreenBatchEntry { ScreenSceneRecord screen; quint64 expectedRowVersion = 0; };
struct ScreenBatchRequest {
    QString projectId, revisionId, operationId, actorUserId;
    quint64 expectedRevisionRowVersion = 0;
    QList<ScreenBatchEntry> screens;
    /// Empty for the original, screens-only batch. Validated v1 directory edit or rollback request.
    QJsonObject wiringUpdate;
    identity::audit::AuditContext auditContext;
};
struct ScreenBatchOperation { QString actorUserId, requestSha256; QJsonObject result; };

struct ScreenPointReference
{
    QString pointId;
    QString nodeId;
};

bool validateCollectorScene(const QJsonObject &scene, QString *error = nullptr);
bool validateCollectorPointType(const QJsonObject &scene, QStringView pointId, QStringView nodeId, QStringView type, QString *error = nullptr);
bool collectorPublishReady(const QJsonObject &scene, QString *error = nullptr);
/// Project centrally confirmed point state meanings into collector bindings.
QJsonObject resolveCollectorPointSemantics(const QJsonObject &scene, QStringView pointId, const QJsonObject &semantics);
QJsonObject collectorRuntimeScene(const QJsonObject &scene, QStringView deviceKey);

bool isScreenIdentifier(QStringView value);
bool decodeScreenScene(QByteArrayView payload, QJsonObject *scene,
                       QString *error = nullptr);
bool validateScreenSceneRecord(const ScreenSceneRecord &record,
                               QString *error = nullptr);
bool validateCadBackground(const QJsonValue &background, QString *error = nullptr);
/// Primary connection nodes also require the equipment directory, even when
/// the drawing contains no device element or point binding.
bool screenRequiresEquipmentDirectory(const QJsonObject &scene);
/// Only an edit of the directory itself can leave a generated draft pending
/// reconciliation. Saving a scene, publishing and restoring require exact references.
enum class ScreenEquipmentCheck { Strict, DirectoryDraftEdit };
bool validateScreenEquipmentReferences(const QJsonObject &scene,
    const equipment::EquipmentDirectory &directory, QString *error = nullptr,
    ScreenEquipmentCheck check = ScreenEquipmentCheck::Strict);
/// Input must have passed decodeScreenScene. Unique point/node pairs only.
QVector<ScreenPointReference> screenPointReferences(const QJsonObject &scene);

/// Collect every screen that references each point in one project revision.
/// All records are validated and the result is replaced only on success.
bool screenPointUsage(const QVector<ScreenSceneRecord> &records,
                      QStringView projectId, QStringView revisionId,
                      QMap<QString, QStringList> *usage, QString *error = nullptr);

}  // namespace powercommscada::screens
