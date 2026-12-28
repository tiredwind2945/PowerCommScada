#pragma once

#include "PumpStatisticsPublicationPrivate.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QSet>
#include "powercommscada/project/LogicalPoint.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QHash>
#include <QDeadlineTimer>

namespace powercommscada::persistence::mysql {
// The revision lock serializes this check with saves of the engineering input.
// Only return stable identities to the repository, never the GLB payload.
inline DbResult<void> validateSiteOwners(QSqlDatabase &database,QStringView revisionId,
                                        const equipment::EquipmentDirectory &directory)
{
    QSqlQuery read(database);
    read.prepare(QStringLiteral(
        "SELECT a.station_id,a.equipment_id FROM project_engineering_setups e "
        "JOIN JSON_TABLE(CONVERT(e.setup_json USING utf8mb4),'$.auxiliarySites.models[*]' "
        "COLUMNS (station_id VARCHAR(64) PATH '$.stationId' ERROR ON ERROR, "
        "NESTED PATH '$.anchors[*]' COLUMNS (equipment_id VARCHAR(64) PATH '$.equipmentId' ERROR ON ERROR))) a "
        "WHERE e.revision_id=? LIMIT 4097"));
    read.addBindValue(revisionId.toString());
    if(!read.exec())return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("无法核对现场模型"),QStringLiteral("MYSQL_AUXILIARY_SITE_READ_FAILED"),true});
    QSet<QString> stations;
    QHash<QString,QString> devices;
    for(const auto &station:directory.stations)stations.insert(station.stationId);
    for(const auto &item:directory.equipment)devices.insert(item.equipmentId,item.stationId);
    int count=0;
    while(read.next()){
        const auto station=read.value(0).toString();
        if(++count>4096||!stations.contains(station)||(!read.value(1).isNull()&&devices.value(read.value(1).toString())!=station))
            return DbResult<void>::failure({DbErrorCode::InvalidData,
                QStringLiteral("请先解除现场模型与站点或设备的关联"),QStringLiteral("AUXILIARY_SITE_REFERENCE_INVALID"),false});
    }
    if(read.lastError().isValid())return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("现场模型引用读取中断"),QStringLiteral("MYSQL_AUXILIARY_SITE_READ_FAILED"),true});
    return DbResult<void>::success();
}

/// Adapter-only validation, on the caller's thread/transaction with the revision
/// lock held. A prospective point update must preserve all equipment references.
inline DbResult<void> validateEquipmentReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, const project::LogicalPoint *replacement = nullptr,
    const PumpPublicationInput &pump = {})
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
    const bool hasDirectory=directory.next();
    equipment::EquipmentDirectory decoded;
    if(hasDirectory&&(!equipment::decodeEquipmentDirectory(directory.value(0).toByteArray(),&decoded)
        || decoded.projectId!=projectId))return invalid(QStringLiteral("EQUIPMENT_DIRECTORY_INVALID"));
    if(!replacement){
        const auto sites=validateSiteOwners(database,revisionId,decoded);
        if(!sites)return sites;
    }
    if(!hasDirectory)return DbResult<void>::success();
    directory.finish();
    if (!replacement) {
        const auto statistics = validatePumpPublication(database, decoded, revisionId, pump);
        if (!statistics) return statistics;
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
