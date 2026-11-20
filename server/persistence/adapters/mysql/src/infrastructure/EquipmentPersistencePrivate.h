#pragma once

#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/LogicalPoint.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QHash>
#include <QDeadlineTimer>

namespace powercommscada::persistence::mysql {
/// Adapter-only validation, on the caller's thread/transaction with the revision
/// lock held. A prospective point update must preserve all equipment references.
inline DbResult<void> validateEquipmentReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, const project::LogicalPoint *replacement = nullptr)
{
    QDeadlineTimer deadline(20000);
    const auto invalid = [](QString diagnostic) {
        return DbResult<void>::failure({DbErrorCode::InvalidData,
            QStringLiteral("设备目录或绑定引用无效"),std::move(diagnostic),false});
    };
    QSqlQuery directory(database);
    directory.prepare(QStringLiteral("SELECT directory_json FROM project_equipment_directories WHERE revision_id=? FOR UPDATE"));
    directory.addBindValue(revisionId.toString());
    if (!directory.exec()) return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("无法核对设备目录"),QStringLiteral("MYSQL_EQUIPMENT_REFERENCE_READ_FAILED"),true});
    if (!directory.next()) return DbResult<void>::success();
    equipment::EquipmentDirectory decoded;
    if (!equipment::decodeEquipmentDirectory(directory.value(0).toByteArray(),&decoded)
        || decoded.projectId!=projectId) return invalid(QStringLiteral("EQUIPMENT_DIRECTORY_INVALID"));
    directory.finish();
    // A saved statistics draft is not an installed producer/consumer. Keep all
    // artifact/publication paths closed until the durable runtime capability is
    // composed. A prospective point edit still performs ordinary reference checks.
    if (!replacement) for (const auto &device : decoded.equipment) {
        if (device.runtimeStatistics && device.runtimeStatistics->enabled)
            return DbResult<void>::failure({DbErrorCode::Conflict,
                QStringLiteral("设备运行统计的持久运行链路尚未开放，不能发布已启用的统计配置"),
                QStringLiteral("EQUIPMENT_STATISTICS_RUNTIME_UNAVAILABLE"), false});
    }
    QHash<QString,QPair<QString,QString>> pointCache;
    for (const auto &reference : equipment::equipmentPointReferences(decoded)) {
        if (deadline.hasExpired()) return DbResult<void>::failure({DbErrorCode::Timeout,
            QStringLiteral("设备引用校验超时"),QStringLiteral("EQUIPMENT_REFERENCE_TIMEOUT"),true});
        QString type,unit;
        if (replacement && reference.pointId==replacement->pointId) {
            if (replacement->projectId!=projectId || replacement->revisionId!=revisionId)
                return invalid(QStringLiteral("DRAFT_POINT_EQUIPMENT_REFERENCED"));
            type=project::logicalPointTypeName(replacement->type);unit=replacement->unit;
        } else if (pointCache.contains(reference.pointId)) {
            type=pointCache.value(reference.pointId).first;unit=pointCache.value(reference.pointId).second;
        } else {
            QSqlQuery point(database);
            point.prepare(QStringLiteral("SELECT point_type,unit FROM logical_points WHERE revision_id=? AND point_id=? FOR UPDATE"));
            point.addBindValue(revisionId.toString());point.addBindValue(reference.pointId);
            if (!point.exec()) return DbResult<void>::failure({DbErrorCode::Unavailable,
                QStringLiteral("无法核对设备点位"),QStringLiteral("MYSQL_EQUIPMENT_POINT_READ_FAILED"),true});
            if (!point.next()) return invalid(QStringLiteral("EQUIPMENT_POINT_MISSING"));
            type=point.value(0).toString();unit=point.value(1).toString();
            pointCache.insert(reference.pointId,{type,unit});
        }
        bool compatible=false;
        for (auto allowed : reference.allowedPointTypes)
            compatible=compatible || equipment::pointSemanticName(allowed)==type;
        if (!compatible || (!reference.unit.isEmpty()&&reference.unit!=unit))
            return invalid(QStringLiteral("DRAFT_POINT_EQUIPMENT_REFERENCED"));
    }
    return DbResult<void>::success();
}
} // namespace powercommscada::persistence::mysql
