#pragma once
#include "powercommscada/equipment/EquipmentScope.h"

namespace powercommscada::equipment {
class IEquipmentScopeRepository {
public:
    virtual ~IEquipmentScopeRepository() = default;
    virtual persistence::DbResult<PointAssignmentRecord> assignments(QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<EquipmentScopeOperation> saveAssignments(const PointAssignmentRecord &,
        quint64 expectedAssignmentVersion, quint64 expectedRevisionVersion, QStringView operationId, ScopeAuthorizer) = 0;
    virtual persistence::DbResult<EquipmentScopeOperation> saveAssignmentChanges(QStringView projectId, QStringView revisionId,
        const QVector<PointAssignmentChange> &, quint64 expectedRevisionVersion, QStringView operationId, ScopeAuthorizer) = 0;
    virtual persistence::DbResult<EquipmentScopePlan> preparePlan(QStringView projectId, QStringView revisionId,
        QStringView planId, ScopeVersionStamp expected, ScopeAuthorizer) = 0;
    virtual persistence::DbResult<EquipmentScopePlan> confirmPlan(QStringView projectId, QStringView planId,
        quint64 expectedPlanVersion, QByteArrayView expectedPlanSha256, QStringView operationId, ScopeAuthorizer) = 0;
    virtual persistence::DbResult<std::optional<EquipmentScopePlan>> plan(QStringView projectId, QStringView planId) = 0;
    virtual persistence::DbResult<std::optional<EquipmentScopeOperation>> operation(QStringView projectId, QStringView operationId) = 0;
    virtual persistence::DbResult<std::optional<SecurityGraphRecord>> loadCurrent(QStringView projectId) = 0;
    virtual persistence::DbResult<QVector<SecurityGraphRecord>> loadAllCurrent() = 0;
    virtual persistence::DbResult<QVector<ScopeSecurityHead>> allSecurityHeads() = 0;
};
}
