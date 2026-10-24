#pragma once
namespace {
QJsonObject publicRelease(const ControlRecoveryRecord &r,const QJsonArray &actions){
    const auto p=r.payload;QJsonObject out;
    for(const auto key:{"schemaVersion","projectId","operationId","commandId","rowVersion","reviewVersion","status","requestedBy","approvedBy","deadline","verificationMethod","observedState","evidenceReference","reason","reasonCode"})out.insert(key,p[key]);
    out["availableActions"]=actions;return {{"schemaVersion",1},{"operation",out}};
}
transport::HttpResponse controlRecoveryHttp(const transport::HttpRequest &context,QString mode,const QJsonObject &body,QString project,QString commandId,QString operationId,
    const ControlActor &actor,IControlHttpBackend &backend,const ControlHttpApi::RecoveryExchange &exchange,bool enabled,const ControlService::Authorizer &authorize){
    ControlRecoveryRequest input;input.projectId=project;input.commandId=commandId;input.operationId=operationId;input.auditRequestId=context.requestId;
    if(mode=="investigation")input.operation=ControlRecoveryOperation::Investigate;
    else if(mode=="operation")input.operation=ControlRecoveryOperation::ReadRelease;
    else if(mode=="request")input.operation=ControlRecoveryOperation::RequestRelease;
    else if(mode=="approve")input.operation=ControlRecoveryOperation::ApproveRelease;
    else return publicError(context,400,"CONTROL_INVALID_REQUEST",QStringLiteral("控制请求字段无效"));
    const auto malformed=[&](int status,QString reason){
        if(mode=="request"||mode=="approve"){
            auto audited=backend.recordRejected(actor,project,{},commandId,mode=="request"?u"control.release":u"control.release.approve",reason,context.requestId);
            if(!audited)return storage(context,audited.error());
        }
        return publicError(context,status,std::move(reason),QStringLiteral("核查或解除条件未满足，请按原标识查证"));
    };
    if(mode=="request"){
        auto keys=QSet<QString>{"schemaVersion","projectId","commandId","operationId","expectedCommandRowVersion","verificationMethod","observedState","evidenceReference","reason"};
        if(body.contains("expectedReviewVersion"))keys.insert("expectedReviewVersion");
        if(!exact(body,keys)||body["schemaVersion"]!=QJsonValue(1)||!body["commandId"].isString()||!body["operationId"].isString()
            ||!number(body["expectedCommandRowVersion"],&input.expectedCommandRowVersion))return malformed(400,"CONTROL_RELEASE_INVALID_REQUEST");
        const auto method=body["verificationMethod"];
        if(method==QJsonValue("on_site_check"))input.verificationMethod=ControlReleaseVerificationMethod::OnSiteCheck;
        else if(method==QJsonValue("independent_readback"))input.verificationMethod=ControlReleaseVerificationMethod::IndependentReadback;
        else return malformed(400,"CONTROL_RELEASE_INVALID_REQUEST");
        if(!body["observedState"].isString()||!body["evidenceReference"].isString()||!body["reason"].isString())return malformed(400,"CONTROL_RELEASE_INVALID_EVIDENCE");
        input.observedState=body["observedState"].toString();input.evidenceReference=body["evidenceReference"].toString();input.reason=body["reason"].toString();
        if(body.contains("expectedReviewVersion")){quint64 review=0;if(!number(body["expectedReviewVersion"],&review))return malformed(409,"CONTROL_RELEASE_REVIEW_CHANGED");input.expectedReviewVersion=review;}
    }else if(mode=="approve"){
        if(!exact(body,{"schemaVersion","projectId","operationId","expectedRowVersion","reviewVersion"})||body["schemaVersion"]!=QJsonValue(1)
            ||!number(body["expectedRowVersion"],&input.expectedRowVersion)||!number(body["reviewVersion"],&input.reviewVersion))return malformed(409,"CONTROL_RELEASE_REVIEW_CHANGED");
    }
    ControlRecoveryService service(backend.repository(),authorize,exchange,enabled,
        [&](const ControlActor &who,QStringView projectId,QStringView command,QStringView action,QStringView reason,QStringView requestId){
            return backend.recordRejected(who,projectId,{},command,action,reason,requestId);
        });
    const auto result=service.execute(input,actor);
    if(!result.succeeded()){
        if(result.storageError)return storage(context,*result.storageError);
        int status=503;switch(result.outcome){
        case ControlRecoveryOutcome::InvalidRequest:status=400;break;
        case ControlRecoveryOutcome::Forbidden:status=403;break;
        case ControlRecoveryOutcome::NotFound:status=404;break;
        case ControlRecoveryOutcome::Conflict:status=409;break;
        default:break;}
        return publicError(context,status,result.reasonCode,QStringLiteral("核查或解除条件未满足，请按原标识查证"));
    }
    QJsonArray actions;for(const auto &action:result.availableActions)actions.append(action);
    if(result.operation)return transport::HttpResponse::json(publicRelease(*result.operation,actions));
    if(result.investigation){const auto &read=*result.investigation;
        return transport::HttpResponse::json({{"schemaVersion",1},{"commandId",read.commandId},{"matched",read.matched},{"releaseEligible",read.releaseEligible},
            {"reasonCode",read.reasonCode},{"evidence",read.evidence?QJsonValue(*read.evidence):QJsonValue(QJsonValue::Null)},{"availableActions",actions}});
    }
    return publicError(context,503,"CONTROL_RECOVERY_UNAVAILABLE",QStringLiteral("控制查证暂不可用"));
}
}
