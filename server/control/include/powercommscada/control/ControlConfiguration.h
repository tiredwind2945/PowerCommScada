#pragma once
#include "powercommscada/control/Control.h"
#include <QJsonArray>

namespace powercommscada::control {
inline constexpr qsizetype MaximumControlPatchBytes = 4 * 1024 * 1024;
struct ControlConfigurationPatch {
    QString projectId, revisionId, operationId;
    quint64 expectedRowVersion = 0, expectedRevisionRowVersion = 0;
    QVector<ControlTarget> upsertTargets;
    QStringList removeTargetIds;
    // Scene syntax and all references are checked together against the locked
    // resulting revision; a patch need not repeat unchanged target definitions.
    QJsonArray upsertScenes;
    QStringList removeSceneIds;
    identity::audit::AuditContext auditContext;
};
struct ControlConfigurationReceipt {
    QString projectId, revisionId, operationId;
    quint64 rowVersion = 0, revisionRowVersion = 0;
    int targetCount = 0, sceneCount = 0, equipmentCount = 0;
    QStringList changedTargetIds, changedSceneIds;
    QByteArray configurationSha256;
};
// Empty output rejects an unknown category or invalid stable identities.
QVector<ControlTarget> controlDevicePreset(QStringView category,QStringView equipmentId,QStringView revisionId,QStringView idPrefix);
bool validateControlConfigurationPatch(const ControlConfigurationPatch &);
QJsonObject controlConfigurationPatchToJson(const ControlConfigurationPatch &);
bool decodeControlConfigurationPatch(const QJsonObject &, ControlConfigurationPatch *);
bool validateControlConfigurationReceipt(const ControlConfigurationReceipt &);
QJsonObject controlConfigurationReceiptToJson(const ControlConfigurationReceipt &);
bool decodeControlConfigurationReceipt(const QJsonObject &, ControlConfigurationReceipt *);
}
