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
        &&(!request.expectedAction||*request.expectedAction==command.target.action)
        &&(!request.expectedEngineeringUnit||(command.target.operation
            &&*request.expectedEngineeringUnit==command.target.operation->unit))
        &&request.sourceGeneration==command.target.sourceGeneration&&request.deadlineUtc==command.deadlineUtc
        &&actor.actorId==command.actor.actorId&&actor.system==command.actor.system;
}
bool feedbackTypeValid(const ControlCommand &command,const realtime::TypedValue &value){
    if(!command.target.operation)return std::holds_alternative<bool>(value);
    return command.target.feedback&&command.target.feedback->predicate
        &&controlObservationSupportsPredicate(*command.target.feedback->predicate,value);
}
bool feedbackValueMatches(const ControlCommand &command,const realtime::TypedValue &value){
    if(!feedbackTypeValid(command,value))return false;
    const auto &feedback=*command.target.feedback;
    if(!command.target.operation)return std::get<bool>(value)==feedback.expectedValue;
    return controlPredicateMatches(*feedback.predicate,value,
        feedback.parameterRelative?QStringView(command.parameter.value):QStringView{});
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
    RuntimeProvider runtime,Dispatcher dispatch,bool enabled,Clock clock,ProtocolExecutionPolicy protocolPolicy,bool managedDirectEnabled)
    :m_repository(repository),m_authorize(std::move(authorize)),m_runtime(std::move(runtime)),
      m_dispatch(std::move(dispatch)),m_clock(std::move(clock)),m_enabled(enabled),m_protocolPolicy(protocolPolicy),m_managedDirectEnabled(managedDirectEnabled) {}

QDateTime ControlService::effectiveNow(const QDateTime &supplied) const {
    QDateTime current;
    try { current=m_clock?m_clock():QDateTime::currentDateTimeUtc(); } catch(...) { return {}; }
    if(!current.isValid()||current.timeSpec()!=Qt::UTC||!supplied.isValid()||supplied.timeSpec()!=Qt::UTC)return {};
    return current>supplied?current:supplied;
}

bool ControlService::allowed(const ControlActor &actor,QStringView permission,
    const ControlCommand &command,const QDateTime &nowUtc) {
    if(!m_authorize||actor.actorId.isEmpty()||(!actor.system&&actor.sessionId.isEmpty())||!actor.authzVersion)return false;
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

QString ControlService::requestBlockReason(const ControlTarget &target,QStringView projectId,
    const ControlActor &actor,const QDateTime &nowUtc) {
    const auto now=effectiveNow(nowUtc);
    ControlCommand probe;probe.projectId=projectId.toString();probe.target=target;probe.actor=actor;
    probe.deadlineUtc=now.addSecs(MaximumControlDeadlineSeconds);
    // Read-only readiness has no caller value. A validated engineering bound
    // is representable on the wire; submission still validates the exact value.
    if(target.operation&&target.action==ControlAction::Setpoint&&target.parameterType==ControlParameterType::Decimal)
        probe.parameter={ControlParameterType::Decimal,target.minimum};
    return eligibility(probe,now,false);
}

QString ControlService::executionBlockReason(const ControlCommand &command,const QDateTime &nowUtc) {
    return eligibility(command,nowUtc,true);
}

QString ControlService::dispatchAuthorizationBlockReason(const ControlCommand &command,const QDateTime &nowUtc) {
    if(!validateControlCommand(command)||command.archived||command.status!=ControlStatus::Dispatching
        ||!command.executionGeneration)return "CONTROL_DISPATCH_INTENT_INVALID";
    const auto persisted=[&]() -> QString {
        auto current=load(command.projectId,command.commandId);
        if(!current.succeeded())return current.reasonCode;
        if(controlCommandToJson(*current.command)!=controlCommandToJson(command))return "CONTROL_DISPATCH_INTENT_CHANGED";
        return {};
    };
    auto blocked=persisted();if(!blocked.isEmpty())return blocked;
    blocked=eligibility(command,nowUtc,true);if(!blocked.isEmpty())return blocked;
    // Authorization may wait for repositories or external runtime inspection.
    // Recheck the durable row after it returns; startup recovery must win.
    blocked=persisted();if(!blocked.isEmpty())return blocked;
    const auto checked=effectiveNow(nowUtc);
    if(!checked.isValid()||checked>=command.deadlineUtc)return "CONTROL_EXPIRED";
    return command.feedbackEvidence&&checked>=command.feedbackEvidence->deadlineUtc?QStringLiteral("CONTROL_FEEDBACK_TIMEOUT"):QString{};
}

QString ControlService::permissiveBlockReason(const ControlTarget &target,QStringView projectId,
    const ControlActor &actor,const QDateTime &nowUtc) {
    if(target.permissives.isEmpty())return {};
    if(!m_runtime)return "CONTROL_PERMISSIVE_UNAVAILABLE";
    try {
        const auto base=m_runtime(projectId,target);
        if(!base||!base->nodeOnline||!base->sessionEpoch)return "CONTROL_PERMISSIVE_UNAVAILABLE";
        for(const auto &p:target.permissives){
            ControlCommand scoped;scoped.projectId=projectId.toString();scoped.target=target;
            scoped.target.pointId=p.pointId;scoped.target.targetBindingId=p.bindingId;scoped.target.sourceGeneration=p.sourceGeneration;scoped.target.permissives.clear();
            if(target.operation){scoped.target.nodeId=p.nodeId;scoped.target.operation->maximumAgeMillis=p.maximumAgeMillis;}
            if(!allowed(actor,u"point.read",scoped,nowUtc))return "CONTROL_FORBIDDEN";
            // eligibility() accepts a system requester only for its published automatic scene.
            // Keep authorization to read the published binding independent of the physical mode.
            if(p.automaticOnly&&!actor.system)continue;
            const auto state=m_runtime(projectId,scoped.target);
            if(!state||!state->current||!state->goodQuality||!state->nodeOnline||!state->sessionEpoch
                ||(scoped.target.nodeId==target.nodeId&&(state->sessionEpoch!=base->sessionEpoch||state->streamId!=base->streamId))
                ||state->configRevision!=target.configRevision||state->sourceGeneration!=p.sourceGeneration||!state->observation)
                return "CONTROL_PERMISSIVE_UNAVAILABLE";
            const auto &point=*state->observation;
            const auto checked=effectiveNow(nowUtc);const auto received=point.receivedTime;
            if(!checked.isValid()||received.seconds>checked.toSecsSinceEpoch()
                ||received.nanos>=1000000000||(received.seconds==checked.toSecsSinceEpoch()&&received.nanos/1000000>checked.toMSecsSinceEpoch()%1000)
                ||point.pointId!=p.pointId||point.bindingId!=p.bindingId||QString::number(point.sourceGeneration)!=p.sourceGeneration
                ||point.quality.validity!=realtime::Validity::Good||point.quality.freshness!=realtime::Freshness::Fresh||point.quality.test||point.quality.substituted)
                return "CONTROL_PERMISSIVE_UNAVAILABLE";
            const auto maxAge=target.operation?p.maximumAgeMillis:30000;
            if(maxAge>0&&(received.seconds<checked.toSecsSinceEpoch()-(maxAge/1000+1)
                ||checked.toMSecsSinceEpoch()-(received.seconds*1000+received.nanos/1000000)>maxAge))return "CONTROL_PERMISSIVE_UNAVAILABLE";
            bool satisfied=false;
            if(target.operation){
                if(!p.predicate||!controlObservationSupportsPredicate(*p.predicate,point.value))return "CONTROL_PERMISSIVE_UNAVAILABLE";
                satisfied=controlPredicateMatches(*p.predicate,point.value);
            }else{
                const auto value=std::get_if<bool>(&point.value);if(!value)return "CONTROL_PERMISSIVE_UNAVAILABLE";
                satisfied=*value==p.expectedValue;
            }
            if(!satisfied){
                if(p.role=="remote")return "CONTROL_REMOTE_REQUIRED";
                if(p.role=="maintenance")return "CONTROL_MAINTENANCE_BLOCKED";
                if(p.role=="fault")return "CONTROL_FAULT_BLOCKED";
                return "CONTROL_PERMIT_BLOCKED";
            }
        }
    } catch(...) {return "CONTROL_PERMISSIVE_UNAVAILABLE";}
    return {};
}

QString ControlService::eligibility(const ControlCommand &command,const QDateTime &nowUtc,
    bool requireApproval,ControlRuntimeState *runtime) {
    if(!m_enabled)return "CONTROL_DISABLED";
    // The v2 execution/feedback capability is enabled only after the complete
    // typed Forward path has been assembled and negotiated. Never down-convert.
    const bool forwardPolicy=(m_protocolPolicy==ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint
            &&command.target.approvalRequired)
        ||(m_protocolPolicy==ProtocolExecutionPolicy::ForwardLoopbackWithoutApproval
            &&!command.target.approvalRequired);
    const bool forwardSetpoint=forwardPolicy
        &&command.idempotencyKey.startsWith("f.")&&command.target.operation
        &&command.target.executionMode=="protocol"&&!command.actor.system
        &&command.target.action==ControlAction::Setpoint
        &&command.target.parameterType==ControlParameterType::Decimal&&!command.target.operation->unit.isEmpty()
        &&command.target.feedback&&command.target.feedback->parameterRelative
        &&command.target.protocolControl&&command.target.protocolControl->encoding
        &&command.target.protocolControl->encoding->typeId==50;
    const bool typedHumanPolicy=m_protocolPolicy==ProtocolExecutionPolicy::HumanDiscreteScenesAndFloatSetpoint;
    const bool managedDirect=m_managedDirectEnabled&&(typedHumanPolicy||
        m_protocolPolicy==ProtocolExecutionPolicy::HumanDiscreteAndScenes)&&isManagedHumanDirect(command);
    const bool humanSetpoint=typedHumanPolicy&&(isManagedHumanFloatSetpoint(command)
        ||(managedDirect&&command.target.operation));
    if(command.target.operation&&!forwardSetpoint&&!humanSetpoint)return "CONTROL_DEVICE_OPERATIONS_UNAVAILABLE";
    if((forwardSetpoint||humanSetpoint)&&!encodeControlWireValue(*command.target.protocolControl->encoding,
            *command.target.operation,command.parameter.value))
        return "CONTROL_PROTOCOL_UNSUPPORTED";
    if(command.archived)return "CONTROL_ARCHIVED";
    const auto checked=effectiveNow(nowUtc);
    if(!checked.isValid()||checked>=command.deadlineUtc)return "CONTROL_EXPIRED";
    if(command.feedbackEvidence&&checked>=command.feedbackEvidence->deadlineUtc)return "CONTROL_FEEDBACK_TIMEOUT";
    if(!command.target.enabled)return "CONTROL_TARGET_DISABLED";
    const bool protocol=command.target.executionMode=="protocol";
    if(protocol){
        const bool scene=command.idempotencyKey.startsWith("s.");
        const bool policy=command.actor.system
            ? m_protocolPolicy==ProtocolExecutionPolicy::AutomaticScenes&&scene
            : (m_protocolPolicy==ProtocolExecutionPolicy::HumanDiscrete&&!scene)
                ||m_protocolPolicy==ProtocolExecutionPolicy::HumanDiscreteAndScenes
                ||m_protocolPolicy==ProtocolExecutionPolicy::HumanDiscreteScenesAndFloatSetpoint
                ||(forwardPolicy&&command.idempotencyKey.startsWith("f.")&&!scene);
        if(!policy||!command.target.protocolControl
            ||(!command.target.protocolControl->selectBeforeExecute&&!managedDirect
                &&(m_protocolPolicy!=ProtocolExecutionPolicy::ForwardLoopbackWithoutApproval||!forwardPolicy
                    ||!command.idempotencyKey.startsWith("f.")||command.actor.system))
            ||(!forwardSetpoint&&!humanSetpoint&&(command.target.action==ControlAction::Setpoint
                ||command.target.parameterType!=ControlParameterType::None)))
            return "CONTROL_PROTOCOL_UNSUPPORTED";
    }else if(command.target.executionMode!="simulation")return "CONTROL_PROTOCOL_UNSUPPORTED";
    if(!allowed(command.actor,u"control.request",command,checked))return "CONTROL_FORBIDDEN";
    if(requireApproval&&command.target.approvalRequired) {
        if(command.approver.actorId.isEmpty()||command.approver.actorId==command.actor.actorId
            ||!command.approvedAtUtc.isValid()||command.approvedAtUtc>=command.deadlineUtc)
            return "CONTROL_APPROVAL_REQUIRED";
        if(!allowed(command.approver,u"control.approve",command,checked))return "CONTROL_APPROVER_FORBIDDEN";
    }
    auto latestTarget=m_repository.findPublishedTarget(command.projectId,command.target.targetId);
    if(!latestTarget)return "CONTROL_STORAGE_UNAVAILABLE";
    if(!latestTarget.value()||!validateControlTarget(*latestTarget.value())
        ||latestTarget.value()->configRevision!=command.target.configRevision)return "CONTROL_REVISION_CHANGED";
    if(controlTargetToJson(*latestTarget.value())!=controlTargetToJson(command.target))return "CONTROL_TARGET_CHANGED";
    if(command.actor.system&&!command.idempotencyKey.startsWith("s."))return "CONTROL_SYSTEM_SCENE_REQUIRED";
    if(command.idempotencyKey.startsWith("s.")){
        auto latest=m_repository.findPublishedTargets(command.projectId);
        if(!latest)return "CONTROL_STORAGE_UNAVAILABLE";
        if(!latest.value()||!validateControlTargetSet(*latest.value())||latest.value()->schemaVersion!=1
            ||latest.value()->revisionId!=command.target.configRevision)return "CONTROL_SCENE_CHANGED";
        const auto parts=command.idempotencyKey.split('.');
        if(parts.size()!=4||controlSceneCommandId(parts[1],parts[2],parts[3].toInt())!=command.idempotencyKey
            ||command.commandId!=command.idempotencyKey)return "CONTROL_SCENE_INVALID";
        const auto &set=*latest.value();const ControlScene *scene=nullptr;
        for(const auto &entry:set.scenes)if(entry.sceneId==parts[1])scene=&entry;
        const auto index=parts[3].toInt();
        if(!scene||!scene->enabled||index>=scene->steps.size()||scene->steps[index].targetId!=command.target.targetId||!(scene->steps[index].parameter==command.parameter))return "CONTROL_SCENE_CHANGED";
        if(scene->trigger?(!command.actor.system||scene->trigger->systemId!=command.actor.actorId):command.actor.system)return "CONTROL_SCENE_ACTOR_MISMATCH";
        const bool hasProtocol=std::any_of(scene->steps.cbegin(),scene->steps.cend(),[&](const auto &step){
            return std::any_of(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==step.targetId&&t.executionMode=="protocol";});
        });
        if(hasProtocol&&!supportedProtocolControlScene(set,*scene))return "CONTROL_PROTOCOL_UNSUPPORTED";
        const auto prefix=scenePrefixBlockReason(set,*scene,command,parts[2],index);
        if(!prefix.isEmpty())return prefix;
        if(scene->trigger){auto source=command;source.target.pointId=scene->trigger->pointId;source.target.nodeId=scene->trigger->nodeId;source.target.equipmentId.clear();if(!allowed(command.actor,u"point.read",source,checked))return "CONTROL_FORBIDDEN";}
        for(const auto &step:scene->steps)for(const auto &target:set.targets)if(target.targetId==step.targetId){
            auto scoped=command;scoped.target=target;
            if(!allowed(command.actor,u"control.request",scoped,checked))return "CONTROL_FORBIDDEN";
        }
    }
    if(!m_runtime)return "CONTROL_RUNTIME_UNAVAILABLE";
    std::optional<ControlRuntimeState> state;
    try { state=m_runtime(command.projectId,command.target); } catch(...) { return "CONTROL_RUNTIME_UNAVAILABLE"; }
    if(!state||!state->nodeOnline||!state->sessionEpoch)return "CONTROL_NODE_OFFLINE";
    if(protocol){if(!state->supportsProtocol||(command.target.feedback&&!state->supportsProtocolFeedback)
            ||(command.idempotencyKey.startsWith("s.")&&!state->supportsProtocolScenes)
            ||(command.actor.system&&!state->supportsAutomaticProtocol)
            ||(forwardSetpoint&&!state->supportsForwardFloatSetpoint)
            ||(managedDirect&&!state->supportsManagedDirect)
            ||(humanSetpoint&&!state->supportsManagedFloatSetpoint))return "CONTROL_PROTOCOL_UNSUPPORTED";}
    else {
        if(!state->supportsSimulation)return "CONTROL_SIMULATION_UNSUPPORTED";
        if(command.actor.system&&!state->supportsAutomaticSimulation)return "CONTROL_AUTOMATIC_UNSUPPORTED";
    }
    if(state->configRevision!=command.target.configRevision)return "CONTROL_REVISION_CHANGED";
    if(state->sourceGeneration!=command.target.sourceGeneration)return "CONTROL_SOURCE_CHANGED";
    if(!state->current||!state->goodQuality)return "CONTROL_INPUT_UNSAFE";
    if(command.executionGeneration&&command.executionGeneration!=state->sessionEpoch)return "CONTROL_EXECUTION_GENERATION_CHANGED";
    if(command.target.feedback){if(!state->feedbackMonitoring)return "CONTROL_FEEDBACK_UNAVAILABLE";const auto &f=*command.target.feedback;auto source=command;source.target.feedback.reset();source.target.permissives.clear();
        source.target.pointId=f.pointId;source.target.targetBindingId=f.bindingId;source.target.sourceGeneration=f.sourceGeneration;
        if(!allowed(command.actor,u"point.read",source,checked)||(requireApproval&&command.target.approvalRequired&&!allowed(command.approver,u"point.read",source,checked)))return "CONTROL_FORBIDDEN";
        const auto input=m_runtime(command.projectId,source.target);
        if(!input||!input->current||!input->goodQuality||!input->nodeOnline||!input->observation||input->streamId.isEmpty()
            ||input->sessionEpoch!=state->sessionEpoch||input->configRevision!=command.target.configRevision||input->sourceGeneration!=f.sourceGeneration
            ||!feedbackTypeValid(command,input->observation->value))return "CONTROL_FEEDBACK_UNAVAILABLE";
        if(command.feedbackEvidence&&input->streamId!=command.feedbackEvidence->streamId)return "CONTROL_FEEDBACK_SOURCE_CHANGED";
    }
    const auto blocked=permissiveBlockReason(command.target,command.projectId,command.actor,checked);
    if(!blocked.isEmpty())return blocked;
    if(requireApproval&&command.target.approvalRequired){
        const auto approvalBlocked=permissiveBlockReason(command.target,command.projectId,command.approver,checked);
        if(!approvalBlocked.isEmpty())return approvalBlocked;
    }
    if(runtime)*runtime=*state;
    return {};
}

QString ControlService::scenePrefixBlockReason(const ControlTargetSet &set,const ControlScene &scene,
    const ControlCommand &command,QStringView runId,int stepIndex){
    for(int index=0;index<stepIndex;++index){
        const auto id=controlSceneCommandId(scene.sceneId,runId,index);
        const auto &step=scene.steps[index];
        const auto target=std::find_if(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==step.targetId;});
        if(target==set.targets.cend())return "CONTROL_SCENE_CHANGED";
        auto previous=m_repository.findCommand(command.projectId,id);
        if(!previous)return "CONTROL_STORAGE_UNAVAILABLE";
        if(!previous.value())return "CONTROL_SCENE_PREVIOUS_INCOMPLETE";
        const auto &prior=*previous.value();
        if(!validateControlCommand(prior)||prior.archived||prior.projectId!=command.projectId
            ||prior.commandId!=id||prior.idempotencyKey!=id||prior.actor.actorId!=command.actor.actorId
            ||prior.actor.system!=command.actor.system||prior.deadlineUtc!=command.deadlineUtc
            ||prior.status!=ControlStatus::ProtocolCompleted||controlTargetToJson(prior.target)!=controlTargetToJson(*target)
            ||!(prior.parameter==step.parameter))return "CONTROL_SCENE_PREVIOUS_INCOMPLETE";
        if(target->executionMode=="protocol"&&(!prior.feedbackEvidence||prior.feedbackEvidence->sample.isEmpty()
            ||prior.reasonCode!="CONTROL_PROTOCOL_FEEDBACK_MATCHED"))return "CONTROL_SCENE_PREVIOUS_INCOMPLETE";
        auto released=m_repository.commandInterlockReleased(command.projectId,id);
        if(!released)return "CONTROL_STORAGE_UNAVAILABLE";
        if(released.value())return "CONTROL_SCENE_PREFIX_RELEASED";
    }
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
    if((request.idempotencyKey.startsWith("s.")||request.commandId.startsWith("s."))&&!request.sceneValidated)return failure(ControlOutcome::InvalidRequest,"CONTROL_SCENE_REQUEST_REQUIRED");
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
        if(request.rejectReplay||!sameRequest(request,actor,*prior.value())
            ||((isManagedHumanFloatSetpoint(*prior.value())||(prior.value()->target.operation
                &&isManagedHumanDirect(*prior.value())))&&!request.expectedEngineeringUnit))
            return failure(ControlOutcome::Conflict,"CONTROL_IDEMPOTENCY_CONFLICT");
        if(!allowed(actor,u"control.read",*prior.value(),nowUtc))return failure(ControlOutcome::Forbidden,"CONTROL_FORBIDDEN");
        return {ControlOutcome::Success,{},*prior.value()};
    }
    if(request.deadlineUtc<=nowUtc||request.deadlineUtc>nowUtc.addSecs(MaximumControlDeadlineSeconds))
        return failure(ControlOutcome::InvalidRequest,"CONTROL_DEADLINE_INVALID");
    auto target=m_repository.findPublishedTarget(request.projectId,request.targetId);
    if(!target)return databaseFailure(target.error());
    if(!target.value()||!validateControlTarget(*target.value()))return failure(ControlOutcome::NotFound,"CONTROL_TARGET_NOT_FOUND");
    ControlCommand command;command.target=*target.value();
    if(request.requireIndependentApproval&&!command.target.approvalRequired)
        return failure(ControlOutcome::Forbidden,"CONTROL_GATEWAY_APPROVAL_POLICY_REQUIRED");
    if(request.expectedAction&&command.target.action!=*request.expectedAction)
        return failure(ControlOutcome::Conflict,"CONTROL_TARGET_ACTION_CONFLICT");
    if(request.expectedEngineeringUnit&&(!command.target.operation
        ||command.target.operation->unit!=*request.expectedEngineeringUnit))
        return failure(ControlOutcome::Conflict,"CONTROL_TARGET_UNIT_CONFLICT");
    if(command.target.operation&&command.target.action==ControlAction::Setpoint
        &&(m_protocolPolicy==ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint
            ||m_protocolPolicy==ProtocolExecutionPolicy::ForwardLoopbackWithoutApproval)
        &&(!request.expectedAction||!request.expectedEngineeringUnit||request.expectedEngineeringUnit->isEmpty()))
        return failure(ControlOutcome::InvalidRequest,"CONTROL_SETPOINT_ROUTE_REQUIRED");
    if(m_protocolPolicy==ProtocolExecutionPolicy::HumanDiscreteScenesAndFloatSetpoint
        &&command.target.operation&&command.target.action==ControlAction::Setpoint
        &&(!request.expectedEngineeringUnit||request.expectedEngineeringUnit->isEmpty()))
        return failure(ControlOutcome::InvalidRequest,"CONTROL_SETPOINT_UNIT_REQUIRED");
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

ControlResult ControlService::requestSceneStep(QStringView projectId,QStringView revisionId,QStringView sceneId,
    QStringView runId,int stepIndex,const QDateTime &deadline,const ControlActor &actor,const QDateTime &nowUtc){
    if(!m_enabled)return failure(ControlOutcome::Disabled,"CONTROL_DISABLED");
    const auto id=controlSceneCommandId(sceneId,runId,stepIndex);
    if(id.isEmpty()||!isControlIdentifier(projectId)||!isControlIdentifier(revisionId))return failure(ControlOutcome::InvalidRequest,"CONTROL_SCENE_INVALID");
    auto result=m_repository.findPublishedTargets(projectId);if(!result)return databaseFailure(result.error());
    if(!result.value()||!validateControlTargetSet(*result.value())||result.value()->schemaVersion!=1||result.value()->projectId!=projectId||result.value()->revisionId!=revisionId)return failure(ControlOutcome::Conflict,"CONTROL_REVISION_CHANGED");
    const auto &set=*result.value();const ControlScene *scene=nullptr;
    for(const auto &entry:set.scenes)if(entry.sceneId==sceneId)scene=&entry;
    if(!scene||!scene->enabled||stepIndex>=scene->steps.size())return failure(ControlOutcome::UnsafeState,"CONTROL_SCENE_DISABLED");
    if(scene->trigger?(!actor.system||scene->trigger->systemId!=actor.actorId):actor.system)return failure(ControlOutcome::Forbidden,"CONTROL_SCENE_ACTOR_MISMATCH");
    QVector<ControlTarget> targets;
    for(const auto &step:scene->steps)for(const auto &target:set.targets)if(target.targetId==step.targetId){
        ControlCommand candidate;candidate.projectId=projectId.toString();candidate.target=target;
        if(!allowed(actor,u"control.request",candidate,nowUtc))return failure(ControlOutcome::Forbidden,"CONTROL_FORBIDDEN");
        targets.append(target);
    }
    const auto &target=targets[stepIndex];
    ControlRequest q{projectId.toString(),id,id,target.targetId,scene->steps[stepIndex].parameter,
        revisionId.toString(),target.sourceGeneration,deadline};q.sceneValidated=true;
    return request(q,actor,nowUtc);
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
    if(command.target.feedback){const auto &f=*command.target.feedback;auto source=command.target;source.feedback.reset();source.permissives.clear();source.pointId=f.pointId;source.targetBindingId=f.bindingId;source.sourceGeneration=f.sourceGeneration;
        const auto input=m_runtime(command.projectId,source);
        if(!input||!input->observation||!input->current||!input->goodQuality)return failure(ControlOutcome::UnsafeState,"CONTROL_FEEDBACK_UNAVAILABLE");
        ControlFeedbackEvidence e;e.armedAtUtc=effectiveNow(nowUtc);e.deadlineUtc=std::min(command.deadlineUtc,e.armedAtUtc.addMSecs(f.timeoutMillis));e.streamId=input->streamId;e.baselineReceived=input->observation->receivedTime;command.feedbackEvidence=e;
    }
    command.executionGeneration=runtime.sessionEpoch;command.auditActorId="control-service";
    auto intention=transition(command,ControlStatus::Dispatching,{},nowUtc,[this,command,nowUtc]{return eligibility(command,nowUtc,true).isEmpty();});
    // Even CommitResultUnknown cannot authorize a send. Startup reconciliation
    // will conservatively turn a committed dispatch intent into ResultUnknown.
    if(!intention.succeeded())return intention;
    command=*intention.command;
    if(!dispatchAuthorizationBlockReason(command,nowUtc).isEmpty())return transition(command,ControlStatus::Rejected,"CONTROL_CHANGED_BEFORE_SEND",nowUtc);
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
    if(result==ControlStatus::ProtocolCompleted&&command.target.feedback){
        if(!command.feedbackEvidence)return failure(ControlOutcome::UnsafeState,"CONTROL_FEEDBACK_UNARMED");
        if(command.feedbackEvidence->protocolCompletedAtUtc.isValid())return current;
        if(effectiveNow(nowUtc)>=command.feedbackEvidence->deadlineUtc)return transition(command,ControlStatus::ResultUnknown,"CONTROL_FEEDBACK_TIMEOUT",nowUtc);
        command.feedbackEvidence->protocolCompletedAtUtc=effectiveNow(nowUtc);
        return transition(command,ControlStatus::Sent,"CONTROL_FEEDBACK_PENDING",nowUtc);
    }
    return transition(command,result,std::move(reasonCode),nowUtc);
}

ControlResult ControlService::observeDependencyLoss(QStringView projectId,QStringView commandId,
    const realtime::PointPartitionIdentity &identity,quint64 sessionEpoch,
    const QSet<QString> &points,const QDateTime &nowUtc) {
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.archived||command.status!=ControlStatus::Sent||identity.projectId!=projectId
        ||identity.nodeId!=command.target.nodeId||identity.configRevision!=command.target.configRevision
        ||sessionEpoch!=command.executionGeneration
        ||(command.feedbackEvidence&&identity.streamId!=command.feedbackEvidence->streamId))return current;
    bool affected=points.contains(command.target.pointId)
        ||(command.target.feedback&&points.contains(command.target.feedback->pointId));
    for(const auto &permit:command.target.permissives)
        if(!permit.automaticOnly||command.actor.system)affected|=points.contains(permit.pointId);
    if(!affected)return current;
    command.auditActorId="control-service";
    return transition(command,ControlStatus::ResultUnknown,"CONTROL_REQUIRED_INPUT_LOST",nowUtc);
}

ControlResult ControlService::observeFeedback(QStringView projectId,QStringView commandId,
    const realtime::PointPartitionBatch *batch,const QDateTime &nowUtc,bool inputLost){
    auto current=load(projectId,commandId);if(!current.succeeded())return current;
    auto command=*current.command;
    if(command.archived||command.status!=ControlStatus::Sent||!command.target.feedback||!command.feedbackEvidence)return current;
    command.auditActorId="control-service";const auto &f=*command.target.feedback;auto &e=*command.feedbackEvidence;
    const auto unknown=[&](QString reason){return transition(command,ControlStatus::ResultUnknown,std::move(reason),nowUtc);};
    const auto checked=effectiveNow(nowUtc);
    if(inputLost)return unknown("CONTROL_FEEDBACK_INPUT_LOST");
    if(!checked.isValid()||checked>=e.deadlineUtc)return unknown("CONTROL_FEEDBACK_TIMEOUT");
    const auto requiredCurrent=[&](const ControlTarget &required){
        const auto observed=m_runtime?m_runtime(projectId,required):std::nullopt;
        return observed&&observed->current&&observed->goodQuality&&observed->nodeOnline
            &&observed->sessionEpoch==command.executionGeneration&&observed->configRevision==command.target.configRevision
            &&observed->sourceGeneration==required.sourceGeneration&&observed->streamId==e.streamId;
    };
    if(!requiredCurrent(command.target))return unknown("CONTROL_REQUIRED_INPUT_LOST");
    for(const auto &permit:command.target.permissives){
        if(permit.automaticOnly&&!command.actor.system)continue;
        auto required=command.target;required.permissives.clear();required.feedback.reset();
        required.pointId=permit.pointId;required.targetBindingId=permit.bindingId;required.sourceGeneration=permit.sourceGeneration;
        if(!requiredCurrent(required))return unknown("CONTROL_REQUIRED_INPUT_LOST");
    }
    auto source=command.target;source.feedback.reset();source.permissives.clear();source.pointId=f.pointId;source.targetBindingId=f.bindingId;source.sourceGeneration=f.sourceGeneration;
    const auto state=m_runtime?m_runtime(projectId,source):std::nullopt;
    if(state&&!state->feedbackMonitoring)return unknown("CONTROL_FEEDBACK_UNAVAILABLE");
    if(!state||!state->current||!state->goodQuality||!state->nodeOnline||state->sessionEpoch!=command.executionGeneration
        ||state->configRevision!=command.target.configRevision||state->sourceGeneration!=f.sourceGeneration||state->streamId!=e.streamId||!state->observation||!feedbackTypeValid(command,state->observation->value))return unknown("CONTROL_FEEDBACK_SOURCE_CHANGED");
    if(!batch||!e.protocolCompletedAtUtc.isValid())return current;
    if(batch->identity.projectId!=projectId||batch->identity.nodeId!=source.nodeId)return current;
    if(batch->identity.configRevision!=command.target.configRevision||batch->identity.streamId!=e.streamId||batch->sessionEpoch!=command.executionGeneration)return unknown("CONTROL_FEEDBACK_SOURCE_CHANGED");
    const auto inFeedbackWindow=[&](const realtime::UtcInstant &time){
        const auto firstSecond=e.armedAtUtc.toSecsSinceEpoch();
        const auto lastSecond=checked.toSecsSinceEpoch();
        if(time.nanos>=1000000000||time.seconds<firstSecond||time.seconds>lastSecond)return false;
        const int millis=int(time.nanos/1000000);
        return (time.seconds!=firstSecond||millis>e.armedAtUtc.time().msec())
            &&(time.seconds!=lastSecond||millis<=checked.time().msec());
    };
    for(const auto &update:batch->updates){const auto &p=update.point;if(p.pointId!=f.pointId)continue;
        if(p.bindingId!=f.bindingId||QString::number(p.sourceGeneration)!=f.sourceGeneration||p.quality.validity!=realtime::Validity::Good
            ||p.quality.freshness!=realtime::Freshness::Fresh||p.quality.test||p.quality.substituted||!feedbackTypeValid(command,p.value))return unknown("CONTROL_FEEDBACK_INPUT_UNSAFE");
        const auto received=p.receivedTime;
        if(!inFeedbackWindow(received)||received.seconds<e.baselineReceived.seconds
            ||(received.seconds==e.baselineReceived.seconds&&received.nanos<=e.baselineReceived.nanos))continue;
        if(p.sourceTime&&p.sourceTime->trusted&&!inFeedbackWindow(p.sourceTime->instant))continue;
        if(!feedbackValueMatches(command,p.value))continue;
        QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false}};
        if(p.quality.raw)quality["raw"]=QJsonObject{{"protocol",p.quality.raw->protocol},{"bits",QString::number(p.quality.raw->bits)}};
        QJsonValue sourceTime=QJsonValue::Null;
        if(p.sourceTime)sourceTime=QJsonObject{{"seconds",QString::number(p.sourceTime->instant.seconds)},{"nanos",int(p.sourceTime->instant.nanos)},{"precision",int(p.sourceTime->precision)},{"trusted",p.sourceTime->trusted}};
        const QJsonValue recorded=command.target.operation?QJsonValue(controlObservationValueToJson(p.value)):QJsonValue(std::get<bool>(p.value));
        e.sample=QJsonObject{{"sequence",QString::number(update.sequence)},{"value",recorded},{"receivedSeconds",QString::number(received.seconds)},{"receivedNanos",int(received.nanos)},{"sourceTime",sourceTime},{"quality",quality}};
        return transition(command,ControlStatus::ProtocolCompleted,
            command.target.executionMode=="protocol"?QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"):QStringLiteral("CONTROL_SIMULATION_FEEDBACK_MATCHED"),nowUtc);
    }
    return current;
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
