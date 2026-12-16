#pragma once

#include "powercommscada/control/IControlRepository.h"
#include <QSet>

namespace powercommscada::control {

enum class ControlOutcome {
    Success, InvalidRequest, Disabled, Forbidden, NotFound, Conflict,
    Unavailable, Unsupported, Expired, UnsafeState
};
struct ControlResult {
    ControlOutcome outcome = ControlOutcome::Unavailable;
    QString reasonCode;
    std::optional<ControlCommand> command;
    bool succeeded() const { return outcome == ControlOutcome::Success && command.has_value(); }
};
enum class ControlDispatchOutcome { NotSent, Sent, ResultUnknown };
// Internal host policy, never accepted from an HTTP payload.
enum class ProtocolExecutionPolicy { Disabled, HumanDiscrete, HumanDiscreteAndScenes, AutomaticScenes,
    ForwardDiscreteAndFloatSetpoint, ForwardLoopbackWithoutApproval, HumanDiscreteScenesAndFloatSetpoint };

class ControlService final {
public:
    // Authorizer must re-read current user/session/role/authzVersion and evaluate
    // one binding for this target's scope. The callback must never trust client flags.
    using Authorizer = std::function<bool(const ControlActor &, QStringView permission,
        const ControlTarget &, QStringView projectId, const QDateTime &nowUtc)>;
    using RuntimeProvider = std::function<std::optional<ControlRuntimeState>(
        QStringView projectId, const ControlTarget &)>;
    using Dispatcher = std::function<ControlDispatchOutcome(const ControlCommand &)>;
    using Clock = std::function<QDateTime()>;

    ControlService(IControlRepository &repository, Authorizer authorize,
        RuntimeProvider runtime, Dispatcher dispatch, bool enabled = false, Clock clock = {},
        ProtocolExecutionPolicy protocolPolicy = ProtocolExecutionPolicy::Disabled, bool managedDirectEnabled=false);
    ControlResult request(const ControlRequest &request, const ControlActor &actor,
                          const QDateTime &nowUtc);
    ControlResult requestSceneStep(QStringView projectId, QStringView revisionId,
        QStringView sceneId, QStringView runId, int stepIndex, const QDateTime &deadline,
        const ControlActor &actor, const QDateTime &nowUtc);
    ControlResult approve(QStringView projectId, QStringView commandId,
        quint64 expectedRowVersion, const ControlActor &actor, const QDateTime &nowUtc);
    ControlResult cancel(QStringView projectId, QStringView commandId,
        quint64 expectedRowVersion, const ControlActor &actor, const QDateTime &nowUtc);
    ControlResult dispatch(QStringView projectId, QStringView commandId,
        quint64 expectedRowVersion, const QDateTime &nowUtc);
    // Caller must authenticate the Forward node and match this exact TLS epoch.
    // A receipt never produces FeedbackVerified; independent feedback remains ProtocolCompleted.
    ControlResult receipt(QStringView projectId, QStringView commandId,
        quint64 executionGeneration, ControlStatus result, QString reasonCode,
        const QDateTime &nowUtc);
    ControlResult expire(QStringView projectId, QStringView commandId,
                         const QDateTime &nowUtc);

    ControlResult observeFeedback(QStringView projectId, QStringView commandId,
        const realtime::PointPartitionBatch *liveBatch, const QDateTime &nowUtc, bool inputLost = false);
    // Trusted ordered scope evidence only; never an HTTP-supplied point list.
    ControlResult observeDependencyLoss(QStringView projectId, QStringView commandId,
        const realtime::PointPartitionIdentity &, quint64 sessionEpoch,
        const QSet<QString> &points, const QDateTime &nowUtc);
    // Read-only request preflight; approval and dispatch remain separate operations.
    QString requestBlockReason(const ControlTarget &target, QStringView projectId,
        const ControlActor &actor, const QDateTime &nowUtc);
    // Eligibility inspection only; sending requires dispatchAuthorizationBlockReason.
    QString executionBlockReason(const ControlCommand &command, const QDateTime &nowUtc);
    // Worker-only: require the exact durable Dispatching row before and after
    // fresh authorization. A cached or reconciled command cannot grant a send.
    QString dispatchAuthorizationBlockReason(const ControlCommand &command, const QDateTime &nowUtc);
    QString permissiveBlockReason(const ControlTarget &target, QStringView projectId,
        const ControlActor &actor, const QDateTime &nowUtc);

private:
    ControlResult load(QStringView projectId, QStringView commandId);
    ControlResult transition(ControlCommand command, ControlStatus status,
        QString reason, const QDateTime &nowUtc, std::function<bool()> authorize = {});
    QString eligibility(const ControlCommand &command, const QDateTime &nowUtc,
                        bool requireApproval, ControlRuntimeState *runtime = nullptr);
    QString scenePrefixBlockReason(const ControlTargetSet &, const ControlScene &,
        const ControlCommand &, QStringView runId, int stepIndex);
    bool allowed(const ControlActor &actor, QStringView permission,
                 const ControlCommand &command, const QDateTime &nowUtc);
    QDateTime effectiveNow(const QDateTime &supplied) const;
    IControlRepository &m_repository;
    Authorizer m_authorize;
    RuntimeProvider m_runtime;
    Dispatcher m_dispatch;
    Clock m_clock;
    bool m_enabled = false;
    ProtocolExecutionPolicy m_protocolPolicy = ProtocolExecutionPolicy::Disabled;
    bool m_managedDirectEnabled=false;
};

} // namespace powercommscada::control
