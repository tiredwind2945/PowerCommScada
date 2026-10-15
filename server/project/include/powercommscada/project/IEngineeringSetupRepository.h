#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include <functional>
#include <optional>

namespace powercommscada::project {
struct EngineeringWriteContext {
    QString operationId,actorUserId;
    QByteArray requestSha256;
    identity::audit::AuditContext auditContext;
    std::function<bool()> authorize;
};
struct EngineeringWriteResult {
    EngineeringOperationRecord operation;
    bool replayed=false;
};
class IEngineeringSetupRepository {
public:
    virtual ~IEngineeringSetupRepository()=default;
    /// One consistent read; a missing setup is represented by rowVersion=0.
    virtual persistence::DbResult<EngineeringSnapshot> snapshot(QStringView projectId,QStringView revisionId)=0;
    virtual persistence::DbResult<EngineeringWriteResult> initialize(QStringView projectId,QStringView revisionId,
        quint64 expectedProjectRowVersion,QStringView name,QStringView scheme,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<EngineeringWriteResult> save(const EngineeringSnapshot &,quint64 expectedSetupRowVersion,
        const QByteArray &setupJson,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<EngineeringWriteResult> generate(const EngineeringSnapshot &,const EngineeringPlan &,
        const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<std::optional<EngineeringOperationRecord>> operation(QStringView projectId,QStringView operationId)=0;
};
} // namespace powercommscada::project
