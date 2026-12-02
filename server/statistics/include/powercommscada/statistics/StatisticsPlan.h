#pragma once
#include "RuntimeStatistics.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include <QHash>
#include <QSet>

namespace powercommscada::statistics {
struct Source {
    QString pointId, bindingId, nodeId, channelId, valueKind;
    bool enabled = false, acquired = false, capabilityAvailable = false;
};
struct DevicePlan {
    QString equipmentId, stationId, areaId, name, category;
    QString runningPointId, faultPointId;
    equipment::RuntimeStatisticsConfig config;
    QByteArray definitionSha256;
};
struct Plan {
    QString projectId, revisionId;
    QByteArray sha256;
    QMap<QString, DevicePlan> devices;
    QMap<QString, Source> sources;
    QHash<QString, QStringList> dependentEquipment;
};
/// Input source lists preserve ambiguity. Choosing the first matching source is
/// not permitted. Construction is all-or-nothing, including capacity failures.
bool compilePlan(const equipment::EquipmentDirectory &, QString revisionId,
                 const QHash<QString, QVector<Source>> &, Plan *, QString *error = nullptr);
QString pumpRunId(const Plan &, qint64 enabledFromNanos);
QJsonObject planJson(const Plan &);
bool decodePlan(const QJsonObject &, Plan *, QString *error = nullptr);
} // namespace powercommscada::statistics
