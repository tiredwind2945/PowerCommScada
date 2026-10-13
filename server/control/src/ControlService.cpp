#include "powercommscada/control/ControlService.h"
#include <limits>

namespace powercommscada::control {
namespace {
ControlResult failure(ControlOutcome outcome, QString reason) { return {outcome,std::move(reason),{}}; }
ControlResult databaseFailure(const persistence::DbError &error) {
    switch(error.code) {
    case persistence::DbErrorCode::Conflict:return failure(ControlOutcome::Conflict,
        error.diagnosticCode==QStringLiteral("CONTROL_TARGET_BUSY")?QStringLiteral("CONTROL_TARGET_BUSY"):QStringLiteral("CONTROL_CONFLICT"));
    case persistence::DbErrorCode::PermissionDenied:return failure(ControlOutcome::Forbidden,"CONTROL_FORBIDDEN");
    case persistence::DbErrorCode::NotFound:return failure(ControlOutcome::NotFound,"CONTROL_NOT_FOUND");
    case persistence::DbErrorCode::InvalidData:return failure(ControlOutcome::InvalidRequest,"CONTROL_INVALID_REQUEST");
    case persistence::DbErrorCode::CapacityExceeded:return failure(ControlOutcome::Unavailable,"CONTROL_CAPACITY_EXCEEDED");
    case persistence::DbErrorCode::CommitResultUnknown:return failure(ControlOutcome::Unavailable,"CONTROL_PERSISTENCE_UNKNOWN");
    default:return failure(ControlOutcome::Unavailable,"CONTROL_STORAGE_UNAVAILABLE");
    }
}
bool sameRequest(const ControlRequest &request,const ControlActor &actor,const ControlCommand &command) {
    return request.projectId==command.projectId&&request.commandId==command.commandId
        &&request.idempotencyKey==command.idempotencyKey&&request.targetId==command.target.targetId
        &&request.parameter==command.parameter&&request.configRevision==command.target.configRevision
        &&request.sourceGeneration==command.target.sourceGeneration&&request.deadlineUtc==command.deadlineUtc
        &&actor.actorId==command.actor.actorId;
}
ControlOutcome eligibilityOutcome(const QString &reason) {
    if(reason=="CONTROL_EXPIRED")return ControlOutcome::Expired;
    if(reason=="CONTROL_FORBIDDEN"||reason=="CONTROL_APPROVER_FORBIDDEN")return ControlOutcome::Forbidden;
    if(reason=="CONTROL_PROTOCOL_UNSUPPORTED")return ControlOutcome::Unsupported;
    if(reason=="CONTROL_STORAGE_UNAVAILABLE")return ControlOutcome::Unavailable;
    return ControlOutcome::UnsafeState;
}
}

ControlService::ControlService(IControlRepository &repository,Authorizer authorize,
    RuntimeProvider runtime,Dispatcher dispatch,bool enabled,Clock clock)
    :m_repository(repository),m_authorize(std::move(authorize)),m_runtime(std::move(runtime)),
      m_dispatch(std::move(dispatch)),m_clock(std::move(clock)),m_enabled(enabled) {}

QDateTime ControlService::effectiveNow(const QDateTime &supplied) const {
    QDateTime current;
    try { current=m_clock?m_clock():QDateTime::currentDateTimeUtc(); } catch(...) { return {}; }
    if(!current.isValid()||current.timeSpec()!=Qt::UTC||!supplied.isValid()||supplied.timeSpec()!=Qt::UTC)return {};
    return current>supplied?current:supplied;
}

bool ControlService::allowed(const ControlActor &actor,QStringView permission,
    const ControlCommand &command,const QDateTime &nowUtc) {
    if(!m_authorize||actor.actorId.isEmpty()||actor.sessionId.isEmpty()||!actor.authzVersion)return false;
    const auto checked=effectiveNow(nowUtc);if(!checked.isValid())return false;
    try { return m_authorize(actor,permission,command.target,command.projectId,checked); }
    catch(...) { return false; }
}

ControlResult ControlService::load(QStringView projectId,QStringView commandId) {
    if(!isControlIdentifier(projectId)||!isControlIdentifier(commandId))return failure(ControlOutcome::InvalidRequest,"CONTROL_INVALID_REQUEST");
    auto result=m_repository.findCommand(projectId,commandId);
    if(!result)return databaseFailure(result.error());
    if(!result.value())return failure(ControlOutcome::NotFound,"CONTROL_NOT_FOUND");
    if(!validateControlCommand(*result.value())||result.value()->projectId!=projectId||result.value()->commandId!=commandId)
        return failure(ControlOutcome::Unavailable,"CONTROL_STORAGE_INVALID");
    return {ControlOutcome::Success,{},*result.value()};
}

QString ControlService::eligibility(const ControlCommand &command,const QDateTime &nowUtc,
    bool requireApproval,ControlRuntimeState *runtime) {
    if(!m_enabled)return "CONTROL_DISABLED";
    if(command.archived)return "CONTROL_ARCHIVED";
    const auto checked=effectiveNow(nowUtc);
    if(!checked.isValid()||checked>=command.deadlineUtc)return "CONTROL_EXPIRED";
    if(!command.target.enabled)return "CONTROL_TARGET_DISABLED";
    if(command.target.executionMode!="simulation")return "CONTROL_PROTOCOL_UNSUPPORTED";
    if(!allowed(command.actor,u"control.request",command,checked))return "CONTROL_FORBIDDEN";
    if(requireApproval&&command.target.approvalRequired) {
        if(command.approver.actorId.isEmpty()||command.approver.actorId==command.actor.actorId
            ||!command.approvedAtUtc.isValid()||command.approvedAtUtc>=command.deadlineUtc)
            return "CONTROL_APPROVAL_REQUIRED";
        if(!allowed(command.approver,u"control.approve",command,checked))return "CONTROL_APPROVER_FORBIDDEN";
    }
    auto latest=m_repository.findPublishedTargets(command.projectId);
    if(!latest)return "CONTROL_STORAGE_UNAVAILABLE";
    if(!latest.value()||!validateControlTargetSet(*latest.value())||latest.value()->projectId!=command.projectId
        ||latest.value()->revisionId!=command.target.configRevision)
        return "CONTROL_REVISION_CHANGED";
    bool matching=false;
    for(const auto &target:latest.value()->targets)
        if(target.targetId==command.target.targetId&&controlTargetToJson(target)==controlTargetToJson(command.target)) { matching=true;break; }
    if(!matching)return "CONTROL_TARGET_CHANGED";
    if(!m_runtime)return "CONTROL_RUNTIME_UNAVAILABLE";
    std::optional<ControlRuntimeState> state;
    try { state=m_runtime(command.projectId,command.target); } catch(...) { return "CONTROL_RUNTIME_UNAVAILABLE"; }
    if(!state||!state->nodeOnline||!state->sessionEpoch)return "CONTROL_NODE_OFFLINE";
    if(!state->supportsSimulation)return "CONTROL_SIMULATION_UNSUPPORTED";
    if(state->configRevision!=command.target.configRevision)return "CONTROL_REVISION_CHANGED";
    if(state->sourceGeneration!=command.target.sourceGeneration)return "CONTROL_SOURCE_CHANGED";
    if(!state->current||!state->goodQuality)return "CONTROL_INPUT_UNSAFE";
    if(command.executionGeneration&&command.executionGeneration!=state->sessionEpoch)return "CONTROL_EXECUTION_GENERATION_CHANGED";
    if(runtime)*runtime=*state;
    return {};
}

ControlResult ControlService::transition(ControlCommand command,ControlStatus status,
    QString reason,const QDateTime &nowUtc,std::function<bool()> authorize) {
    if(command.archived||!controlTransitionAllowed(command.status,status))return failure(ControlOutcome::UnsafeState,"CONTROL_INVALID_TRANSITION");
    const auto previousVersion=command.rowVersion;
    if(previousVersion==std::numeric_limits<quint64>::max())return failure(ControlOutcome::Unavailable,"CONTROL_VERSION_EXHAUSTED");
    command.status=status;command.reasonCode=std::move(reason);command.updatedAtUtc=effectiveNow(nowUtc);++command.rowVersion;
    if(!validateControlCommand(command))return failure(ControlOutcome::InvalidRequest,"CONTROL_INVALID_TRANSITION");
    auto result=m_repository.transitionCommand(command,previousVersion,std::move(authorize));
    if(!result)return databaseFailure(result.error());
    if(!validateControlCommand(result.value())||result.value().commandId!=command.commandId
        ||result.value().projectId!=command.projectId||result.value().status!=status
        ||result.value().rowVersion!=command.rowVersion||!sameControlCommandIdentity(command,result.value()))
        return failure(ControlOutcome::Unavailable,"CONTROL_STORAGE_INVALID");
    return {ControlOutcome::Success,{},result.value()};
}

ControlResult ControlService::request(const ControlRequest &request,const ControlActor &actor,const QDateTime &nowUtc) {
    if(!m_enabled)return failure(ControlOutcome::Disabled,"CONTROL_DISABLED");
    if(!isControlIdentifier(request.projectId)||!isControlIdentifier(request.commandId)||!isControlIdentifier(request.idempotencyKey)
        ||!isControlIdentifier(request.targetId)||!isControlIdentifier(request.configRevision)||!nowUtc.isValid()||nowUtc.timeSpec()!=Qt::UTC
        ||!request.deadlineUtc.isValid()||request.deadlineUtc.timeSpec()!=Qt::UTC)
        return failure(ControlOutcome::InvalidRequest,"CONTROL_INVALID_REQUEST");
    // Locate the immutable receipt before checking today's version/expiry. A safe
    // replay reads the already stored result, it never creates a new execution.
    auto prior=m_repository.findByIdempotency(request.projectId,actor.actorId,request.idempotencyKey);
    if(!prior)return databaseFailure(prior.error());
    if(prior.value()) {
        if(!validateControlCommand(*prior.value()))return failure(ControlOutcome::Unavailable,"CONTROL_STORAGE_INVALID");
        if(!sameRequest(request,actor,*prior.value()))return failure(ControlOutcome::Conflict,"CONTROL_IDEMPOTENCY_CONFLICT");
        if(!allowed(actor,u"control.read",*prior.value(),nowUtc))return failure(ControlOutcome::Forbidden,"CONTROL_FORBIDDEN");
        return {ControlOutcome::Success,{},*prior.value()};
    }
    if(request.deadlineUtc<=nowUtc||request.deadlineUtc>nowUtc.addSecs(MaximumControlDeadlineSeconds))
        return failure(ControlOutcome::InvalidRequest,"CONTROL_DEADLINE_INVALID");
    auto targets=m_repository.findPublishedTargets(request.projectId);
    if(!targets)return databaseFailure(targets.error());
    if(!targets.value()||!validateControlTargetSet(*targets.value())||targets.value()->projectId!=request.projectId)
        return failure(ControlOutcome::NotFound,"CONTROL_TARGET_NOT_FOUND");
    ControlCommand command; bool found=false;
    for(const auto &target:targets.value()->targets)if(target.targetId==request.targetId) {command.target=target;found=true;break;}
    if(!found)return failure(ControlOutcome::NotFound,"CONTROL_TARGET_NOT_FOUND");
    if(command.target.configRevision!=request.configRevision||command.target.sourceGeneration!=request.sourceGeneration)
        return failure(ControlOutcome::Conflict,"CONTROL_TARGET_VERSION_CONFLICT");
    command.projectId=request.projectId;command.commandId=request.commandId;command.idempotencyKey=request.idempotencyKey;
    command.parameter=request.parameter;command.actor=actor;command.deadlineUtc=request.deadlineUtc;
    command.createdAtUtc=command.updatedAtUtc=nowUtc;command.status=command.target.approvalRequired?ControlStatus::AwaitingApproval:ControlStatus::Ready;
    command.requestSha256=controlCommandDigest(command);command.auditActorId=actor.actorId;
    if(!validateControlCommand(command))return failure(ControlOutcome::InvalidRequest,"CONTROL_INVALID_REQUEST");
    const auto reason=eligibility(command,nowUtc,false);
    if(!reason.isEmpty())return failure(eligibilityOutcome(reason),reason);
    auto created=m_repository.createCommand(command,MaximumPendingControlCommands,[this,command,nowUtc]{return eligibility(command,nowUtc,false).isEmpty();});
    if(!created)return databaseFailure(created.error());
    if(!validateControlCommand(created.value())||!sameControlCommandIdentity(command,created.value()))
        return failure(ControlOutcome::Unavailable,"CONTROL_STORAGE_INVALID");
    return {ControlOutcome::Success,{},created.value()};
}

ControlResult ControlService::approve(QStringView projectId,QStringView commandId,quint64 expectedRowVersion,
    const ControlActor &actor,const QDateTime &nowUtc) {
    if(!m_enabled)return failure(ControlOutcome::Disabled,"CONTROL_DISABLED");
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.rowVersion!=expectedRowVersion)return failure(ControlOutcome::Conflict,"CONTROL_CONFLICT");
    if(command.archived||command.status!=ControlStatus::AwaitingApproval)return failure(ControlOutcome::UnsafeState,"CONTROL_APPROVAL_NOT_PENDING");
    if(actor.actorId==command.actor.actorId)return failure(ControlOutcome::Forbidden,"CONTROL_SELF_APPROVAL_FORBIDDEN");
    if(!allowed(actor,u"control.approve",command,nowUtc))return failure(ControlOutcome::Forbidden,"CONTROL_FORBIDDEN");
    const auto reason=eligibility(command,nowUtc,false);
    if(!reason.isEmpty())return transition(command,reason=="CONTROL_EXPIRED"?ControlStatus::Expired:ControlStatus::Rejected,reason,nowUtc);
    command.approver=actor;command.approvedAtUtc=effectiveNow(nowUtc);command.auditActorId=actor.actorId;
    return transition(command,ControlStatus::Ready,{},nowUtc,[this,command,nowUtc]{return eligibility(command,nowUtc,true).isEmpty();});
}

ControlResult ControlService::cancel(QStringView projectId,QStringView commandId,quint64 expectedRowVersion,
    const ControlActor &actor,const QDateTime &nowUtc) {
    if(!m_enabled)return failure(ControlOutcome::Disabled,"CONTROL_DISABLED");
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.rowVersion!=expectedRowVersion)return failure(ControlOutcome::Conflict,"CONTROL_CONFLICT");
    if(command.archived||(command.status!=ControlStatus::AwaitingApproval&&command.status!=ControlStatus::Ready))
        return failure(ControlOutcome::UnsafeState,"CONTROL_ALREADY_DISPATCHED");
    if(!allowed(actor,u"control.cancel",command,nowUtc))return failure(ControlOutcome::Forbidden,"CONTROL_FORBIDDEN");
    command.auditActorId=actor.actorId;
    return transition(command,ControlStatus::Cancelled,{},nowUtc,[this,actor,command,nowUtc]{return allowed(actor,u"control.cancel",command,nowUtc);});
}

ControlResult ControlService::dispatch(QStringView projectId,QStringView commandId,quint64 expectedRowVersion,const QDateTime &nowUtc) {
    if(!m_enabled)return failure(ControlOutcome::Disabled,"CONTROL_DISABLED");
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.rowVersion!=expectedRowVersion)return failure(ControlOutcome::Conflict,"CONTROL_CONFLICT");
    if(command.archived||command.status!=ControlStatus::Ready)return failure(ControlOutcome::UnsafeState,"CONTROL_NOT_READY");
    ControlRuntimeState runtime;const auto reason=eligibility(command,nowUtc,true,&runtime);
    if(!reason.isEmpty())return transition(command,reason=="CONTROL_EXPIRED"?ControlStatus::Expired:ControlStatus::Rejected,reason,nowUtc);
    command.executionGeneration=runtime.sessionEpoch;command.auditActorId="control-service";
    auto intention=transition(command,ControlStatus::Dispatching,{},nowUtc,[this,command,nowUtc]{return eligibility(command,nowUtc,true).isEmpty();});
    // Even CommitResultUnknown cannot authorize a send. Startup reconciliation
    // will conservatively turn a committed dispatch intent into ResultUnknown.
    if(!intention.succeeded())return intention;
    command=*intention.command;
    if(!eligibility(command,nowUtc,true).isEmpty())return transition(command,ControlStatus::Rejected,"CONTROL_CHANGED_BEFORE_SEND",nowUtc);
    if(!m_dispatch)return transition(command,ControlStatus::Rejected,"CONTROL_DISPATCH_UNAVAILABLE",nowUtc);
    ControlDispatchOutcome sent=ControlDispatchOutcome::ResultUnknown;
    try { sent=m_dispatch(command); } catch(...) { sent=ControlDispatchOutcome::ResultUnknown; }
    if(sent==ControlDispatchOutcome::NotSent)return transition(command,ControlStatus::Rejected,"CONTROL_NOT_SENT",nowUtc);
    if(sent==ControlDispatchOutcome::ResultUnknown)return transition(command,ControlStatus::ResultUnknown,"COMMAND_RESULT_UNKNOWN",nowUtc);
    return transition(command,ControlStatus::Sent,{},nowUtc);
}

ControlResult ControlService::receipt(QStringView projectId,QStringView commandId,quint64 executionGeneration,
    ControlStatus result,QString reasonCode,const QDateTime &nowUtc) {
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.archived||!executionGeneration||command.executionGeneration!=executionGeneration)
        return failure(ControlOutcome::UnsafeState,"CONTROL_RECEIPT_GENERATION_MISMATCH");
    if(result!=ControlStatus::ProtocolCompleted&&result!=ControlStatus::Rejected&&result!=ControlStatus::ResultUnknown)
        return failure(ControlOutcome::Unsupported,"CONTROL_RECEIPT_UNSUPPORTED");
    if(command.status==result)return current;
    if(command.status!=ControlStatus::Sent)return failure(ControlOutcome::UnsafeState,"CONTROL_RECEIPT_NOT_PENDING");
    command.auditActorId="control-service";
    return transition(command,result,std::move(reasonCode),nowUtc);
}

ControlResult ControlService::expire(QStringView projectId,QStringView commandId,const QDateTime &nowUtc) {
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.archived||controlStatusTerminal(command.status))return current;
    const auto checked=effectiveNow(nowUtc);
    if(!checked.isValid()||checked<command.deadlineUtc)return failure(ControlOutcome::UnsafeState,"CONTROL_DEADLINE_NOT_REACHED");
    command.auditActorId="control-service";
    const bool attempted=command.status==ControlStatus::Dispatching||command.status==ControlStatus::Sent;
    return transition(command,attempted?ControlStatus::ResultUnknown:ControlStatus::Expired,
        attempted?QStringLiteral("COMMAND_RESULT_UNKNOWN"):QStringLiteral("CONTROL_EXPIRED"),nowUtc);
}
} // namespace powercommscada::control
