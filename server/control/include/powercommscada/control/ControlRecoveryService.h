#pragma once
#include "powercommscada/control/ControlService.h"
#include <QStringList>

namespace powercommscada::control {
enum class ControlRecoveryOperation { Investigate, ReadRelease, RequestRelease, ApproveRelease };
enum class ControlReleaseVerificationMethod { Unspecified, OnSiteCheck, IndependentReadback };
struct ControlRecoveryRequest {
    ControlRecoveryOperation operation = ControlRecoveryOperation::Investigate;
    QString projectId, commandId, operationId;
    quint64 expectedCommandRowVersion = 0, expectedRowVersion = 0, reviewVersion = 0;
    std::optional<quint64> expectedReviewVersion;
    ControlReleaseVerificationMethod verificationMethod = ControlReleaseVerificationMethod::Unspecified;
    QString observedState, evidenceReference, reason;
    QString auditRequestId; // Supplied by the trusted transport adapter, never client identity.
};
enum class ControlRecoveryOutcome { Success, InvalidRequest, Forbidden, NotFound, Conflict, StorageError };
struct ControlRecoveryInvestigation {
    QString commandId, reasonCode;
    bool matched = false, releaseEligible = false;
    std::optional<QJsonObject> evidence;
};
struct ControlRecoveryResult {
    ControlRecoveryOutcome outcome = ControlRecoveryOutcome::Success;
    QString reasonCode;
    std::optional<persistence::DbError> storageError;
    std::optional<ControlRecoveryInvestigation> investigation;
    std::optional<ControlRecoveryRecord> operation;
    QStringList availableActions;
    bool succeeded() const { return outcome == ControlRecoveryOutcome::Success; }
};
class ControlRecoveryService final {
public:
    using RecoveryExchange = std::function<QJsonObject(const ControlCommand &,const QJsonObject &,std::function<bool()>)>;
    using RejectedAudit = std::function<persistence::DbResult<void>(const ControlActor &,QStringView projectId,
        QStringView commandId,QStringView action,QStringView reason,QStringView requestId)>;
    using Clock = std::function<QDateTime()>;
    ControlRecoveryService(IControlRepository &,ControlService::Authorizer,RecoveryExchange,
        bool enabled,RejectedAudit,Clock = {});
    ControlRecoveryResult execute(const ControlRecoveryRequest &,const ControlActor &);
private:
    IControlRepository &m_repository;
    ControlService::Authorizer m_authorize;
    RecoveryExchange m_exchange;
    bool m_enabled = false;
    RejectedAudit m_rejectedAudit;
    Clock m_clock;
};
} // namespace powercommscada::control
