#include "powercommscada/control/ControlRecoveryService.h"
#include "powercommscada/control/ControlRecoveryEvidence.h"
#include <powercomm/controlwire/ProtocolRecovery.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace powercommscada::control {
namespace {
QJsonObject recoveryActor(const ControlActor&a){return {{"actorId",a.actorId},{"sessionId",a.sessionId},{"authzVersion",QString::number(a.authzVersion)}};}
ControlActor recoveryActor(const QJsonObject&a){return {a["actorId"].toString(),a["sessionId"].toString(),a["authzVersion"].toString().toULongLong(),false};}
bool correlateJournal(const ControlCommand &c,const QVector<ControlRecoveryRecord>&records,const QJsonObject &result,QJsonObject *evidence,QString *reason){
    using namespace PowerComm::ControlWire;
    const auto reject=[&](const char *code){*reason=QString::fromLatin1(code);return false;};
    if(result.isEmpty())return reject("CONTROL_JOURNAL_QUERY_UNAVAILABLE");
    if(!result["available"].toBool()){
        const auto code=result["reasonCode"].toString();
        if(QStringList{"CONTROL_JOURNAL_BRIDGE_UNAVAILABLE","CONTROL_JOURNAL_AUTHORIZATION_REJECTED","CONTROL_JOURNAL_SESSION_UNAVAILABLE",
            "CONTROL_JOURNAL_SESSION_CLOSED","CONTROL_JOURNAL_QUERY_REJECTED","CONTROL_JOURNAL_QUERY_TIMEOUT","CONTROL_JOURNAL_IDENTITY_MISMATCH"}.contains(code)){
            *reason=code;return false;
        }
        return reject("CONTROL_JOURNAL_STORAGE_UNAVAILABLE");
    }
    if(!result["found"].toBool())return reject("CONTROL_JOURNAL_COMMAND_NOT_FOUND");
    const auto record=result["record"].toObject();
    if(!validJournalRecord(record))return reject("CONTROL_JOURNAL_RECORD_INVALID");
    if(record["legacyUnmapped"].toBool())return reject("CONTROL_JOURNAL_LEGACY_UNMAPPED");
    const auto old=journalRecordExecution(record);if(!old||old->sessionEpoch!=c.executionGeneration)return reject("CONTROL_JOURNAL_GENERATION_MISMATCH");
    ControlCommand original;if(!decodeControlCommand(QJsonDocument(old->command).toJson(QJsonDocument::Compact),&original)
        ||!sameControlCommandIdentity(original,c)||original.requestSha256!=c.requestSha256)return reject("CONTROL_JOURNAL_COMMAND_MISMATCH");
    if(c.feedbackEvidence){if(!original.feedbackEvidence||original.feedbackEvidence->armedAtUtc!=c.feedbackEvidence->armedAtUtc
        ||original.feedbackEvidence->streamId!=c.feedbackEvidence->streamId||original.feedbackEvidence->baselineReceived.seconds!=c.feedbackEvidence->baselineReceived.seconds
        ||original.feedbackEvidence->baselineReceived.nanos!=c.feedbackEvidence->baselineReceived.nanos)return reject("CONTROL_JOURNAL_FEEDBACK_MISMATCH");}
    bool legacy=true,endpoint=false;
    for(const auto&r:records){if(r.archived)continue;
        if(r.kind=="execution"){
            if(r.payload["legacyCorrelated"].toBool()){
                if(r.payload["executionSha256"]!=QString::fromLatin1(old->digest().toHex()))return reject("CONTROL_JOURNAL_EXECUTION_MISMATCH");
            }else{auto exact=requestExecution(r.payload["request"].toObject(),false,old->managedDirect());if(!exact||exact->routedCommand()!=old->routedCommand()||r.payload["executionSha256"]!=QString::fromLatin1(old->digest().toHex()))return reject("CONTROL_JOURNAL_EXECUTION_MISMATCH");}
            legacy=false;
        }
        if(r.kind=="occupancy"&&r.payload["resource"].toArray().first().toString()=="iec104"){
            endpoint=true;if(QString::fromUtf8(QJsonDocument(r.payload["resource"].toArray()).toJson(QJsonDocument::Compact))!=record["endpointKey"].toString())return reject("CONTROL_JOURNAL_ENDPOINT_MISMATCH");
        }
    }
    if(!endpoint)return reject("CONTROL_JOURNAL_ENDPOINT_MISSING");
    *evidence={{"nodeId",result["nodeId"]},{"instanceId",result["instanceId"]},{"sessionEpoch",result["sessionEpoch"]},
        {"journalId",record["journalId"]},{"journalVersion",record["version"]},{"journalSha256",QString::fromLatin1(journalRecordDigest(record))},
        {"state",record["state"]},{"held",!record["released"].toBool()&&QStringList{"select_intent","selected","execute_intent","result_unknown"}.contains(record["state"].toString())},
        {"executionSha256",QString::fromLatin1(old->digest().toHex())},{"legacyCorrelated",legacy},{"record",record}};return true;
}
} // namespace
ControlRecoveryService::ControlRecoveryService(IControlRepository &repository,ControlService::Authorizer authorize,
    RecoveryExchange exchange,bool enabled,RejectedAudit audit,Clock clock)
    :m_repository(repository),m_authorize(std::move(authorize)),m_exchange(std::move(exchange)),m_enabled(enabled),m_rejectedAudit(std::move(audit)),m_clock(std::move(clock)){}
ControlRecoveryResult ControlRecoveryService::execute(const ControlRecoveryRequest &input,const ControlActor &actor){
    auto &repo=m_repository;const auto &authorize=m_authorize;const auto &exchange=m_exchange;const bool enabled=m_enabled;
    const auto mode=input.operation;QString project=input.projectId,commandId=input.commandId,operationId=input.operationId;
    const auto now=[&] {return m_clock?m_clock():QDateTime::currentDateTimeUtc();};
    const auto storageFailure=[](const persistence::DbError &error){ControlRecoveryResult out;out.outcome=ControlRecoveryOutcome::StorageError;out.storageError=error;return out;};
    auto rejected=[&](ControlRecoveryOutcome outcome,QString reason){
        if(mode==ControlRecoveryOperation::RequestRelease||mode==ControlRecoveryOperation::ApproveRelease){
            auto audited=m_rejectedAudit?m_rejectedAudit(actor,project,commandId,mode==ControlRecoveryOperation::RequestRelease?u"control.release":u"control.release.approve",reason,input.auditRequestId):persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("控制拒绝审计不可用"),QStringLiteral("CONTROL_RECOVERY_AUDIT_UNAVAILABLE"),false});
            if(!audited)return storageFailure(audited.error());
        }
        ControlRecoveryResult out;out.outcome=outcome;out.reasonCode=std::move(reason);return out;
    };
    switch(mode){case ControlRecoveryOperation::Investigate:case ControlRecoveryOperation::ReadRelease:
        case ControlRecoveryOperation::RequestRelease:case ControlRecoveryOperation::ApproveRelease:break;
        default:return rejected(ControlRecoveryOutcome::InvalidRequest,"CONTROL_INVALID_REQUEST");}
    if(!isControlIdentifier(project))return rejected(ControlRecoveryOutcome::InvalidRequest,"CONTROL_INVALID_REQUEST");
    if(actor.system)return rejected(ControlRecoveryOutcome::Forbidden,"CONTROL_RELEASE_HUMAN_REQUIRED");
    std::optional<ControlRecoveryRecord> existing;
    if(mode==ControlRecoveryOperation::ApproveRelease||mode==ControlRecoveryOperation::ReadRelease||mode==ControlRecoveryOperation::RequestRelease&&!operationId.isEmpty()){
        auto found=repo.findRelease(project,operationId);if(!found)return storageFailure(found.error());existing=found.value();
        if(existing){if(existing->archived)return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_ARCHIVED");commandId=existing->commandId;}
        else if(mode!=ControlRecoveryOperation::RequestRelease)return rejected(ControlRecoveryOutcome::NotFound,"CONTROL_RELEASE_NOT_FOUND");
    }
    auto found=repo.findCommand(project,commandId);if(!found)return storageFailure(found.error());if(!found.value())return rejected(ControlRecoveryOutcome::NotFound,"CONTROL_COMMAND_NOT_FOUND");const auto command=*found.value();
    const auto allowed=[&](const ControlActor &a,QStringView action){return authorize&&authorize(a,action,command.target,project,now());};
    if(!allowed(actor,u"control.read"))return rejected(ControlRecoveryOutcome::Forbidden,"CONTROL_ACCESS_DENIED");
    auto actions=[&](){QStringList values{"control.read"};if(enabled&&allowed(actor,u"control.release"))values.append("control.release");if(enabled&&allowed(actor,u"control.release.approve"))values.append("control.release.approve");return values;};
    const auto releaseResult=[&](const ControlRecoveryRecord &record){ControlRecoveryResult out;out.operation=record;out.availableActions=actions();return out;};
    if(mode==ControlRecoveryOperation::ReadRelease)return releaseResult(*existing);
    if(mode!=ControlRecoveryOperation::Investigate&&(!enabled||!exchange))return rejected(ControlRecoveryOutcome::Forbidden,"CONTROL_RELEASE_DISABLED");
    auto records=repo.recoveryRecords(project,commandId);if(!records)return storageFailure(records.error());
    const auto query=[&](){return exchange?exchange(command,{},[&]{return allowed(actor,u"control.read");}):QJsonObject{};};
    const auto result=query();QJsonObject evidence;QString correlationReason;const bool matched=correlateJournal(command,records.value(),result,&evidence,&correlationReason);
    const bool eligible=matched&&result["releaseSupported"]==QJsonValue(true)&&!command.archived&&command.status==ControlStatus::ResultUnknown&&command.deadlineUtc<=now()
        &&QStringList{"result_unknown","protocol_completed","rejected"}.contains(evidence["state"].toString());
    if(mode==ControlRecoveryOperation::Investigate){
        QJsonObject summary=evidence;summary.remove("record");
        ControlRecoveryResult out;out.investigation=ControlRecoveryInvestigation{commandId,
            matched?QStringLiteral("CONTROL_JOURNAL_CORRELATED"):correlationReason,matched,eligible&&enabled,
            matched?std::optional<QJsonObject>{summary}:std::nullopt};out.availableActions=actions();return out;
    }
    if(!eligible)return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_EVIDENCE_INCOMPLETE");
    if(mode==ControlRecoveryOperation::RequestRelease){
        quint64 review=0;
        const auto method=input.verificationMethod==ControlReleaseVerificationMethod::OnSiteCheck?QStringLiteral("on_site_check"):
            input.verificationMethod==ControlReleaseVerificationMethod::IndependentReadback?QStringLiteral("independent_readback"):QString{};
        if(input.commandId!=commandId||!isControlIdentifier(operationId)||input.expectedCommandRowVersion!=command.rowVersion||method.isEmpty())
            return rejected(ControlRecoveryOutcome::InvalidRequest,"CONTROL_RELEASE_INVALID_REQUEST");
        const QVector<QPair<QString,int>> text{{input.observedState,128},{input.evidenceReference,256},{input.reason,512}};
        for(const auto &value:text)if(value.first.trimmed().isEmpty()||value.first.size()>value.second
            ||std::any_of(value.first.cbegin(),value.first.cend(),[](QChar c){return c.category()==QChar::Other_Control;}))
            return rejected(ControlRecoveryOutcome::InvalidRequest,"CONTROL_RELEASE_INVALID_EVIDENCE");
        if(!allowed(actor,u"control.release"))return rejected(ControlRecoveryOutcome::Forbidden,"CONTROL_RELEASE_FORBIDDEN");
        if(existing){
            if(existing->payload["status"]==QJsonValue("completed")||!input.expectedReviewVersion.has_value()){
                bool same=existing->payload["requestedBy"]==actor.actorId&&existing->payload["verificationMethod"]==method&&existing->payload["observedState"]==input.observedState&&existing->payload["evidenceReference"]==input.evidenceReference&&existing->payload["reason"]==input.reason;
                return same?releaseResult(*existing):rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_IDEMPOTENCY_CONFLICT");
            }
            review=*input.expectedReviewVersion;if(review!=existing->payload["reviewVersion"].toString().toULongLong())return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_REVIEW_CHANGED");
        }else if(input.expectedReviewVersion.has_value())return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_NOT_FOUND");
        if(evidence["legacyCorrelated"].toBool()){
            ControlRecoveryRecord legacy;legacy.projectId=project;legacy.commandId=commandId;legacy.kind="execution";legacy.recordId=recoveryRecordId(u"execution",commandId);
            legacy.payload={{"request",QJsonObject{{"projectId",project},{"commandId",commandId}}},{"executionSha256",evidence["executionSha256"]},{"legacyCorrelated",true},{"journal",evidence["record"]}};
            auto saved=repo.saveRecoveryRecord(legacy,0,[&]{return allowed(actor,u"control.release");});if(!saved)return storageFailure(saved.error());
            evidence["legacyCorrelated"]=false;
        }
        ControlRecoveryRecord next=existing.value_or(ControlRecoveryRecord{});next.projectId=project;next.commandId=commandId;next.recordId=operationId;next.kind="release";
        const quint64 expected=existing?existing->rowVersion:0;next.rowVersion=expected+1;
        auto p=next.payload;QJsonArray reviews=p["reviews"].toArray();if(existing){auto past=p;past.remove("reviews");reviews.append(past);}if(reviews.size()>32)return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_REVIEW_CAPACITY");
        p={{"schemaVersion",1},{"projectId",project},{"operationId",operationId},{"commandId",commandId},{"rowVersion",QString::number(next.rowVersion)},
            {"reviewVersion",QString::number(review+1)},{"status","awaiting_approval"},{"requestedBy",actor.actorId},{"approvedBy",""},
            {"requestedActor",recoveryActor(actor)},{"approvedActor",QJsonObject{}},{"deadline",now().addSecs(120).toString(Qt::ISODateWithMs)},
            {"verificationMethod",method},{"observedState",input.observedState},{"evidenceReference",input.evidenceReference},{"reason",input.reason},
            {"auditRequestId",input.auditRequestId},{"reasonCode","CONTROL_RELEASE_AWAITING_APPROVAL"},{"evidence",evidence},{"reviews",reviews},{"auditActorId",actor.actorId}};
        QJsonArray resourceKeys;for(const auto&r:records.value())if(r.kind=="occupancy"&&!r.archived)resourceKeys.append(r.resourceKey);
        p["releaseIdentity"]=existing?existing->payload["releaseIdentity"]:QJsonValue(recoveryDigest({{"projectId",project},{"operationId",operationId},{"commandId",commandId},{"requestSha256",QString::fromLatin1(command.requestSha256)},{"resources",resourceKeys}}));
        p["reviewSha256"]=recoveryDigest(p);next.payload=p;
        auto saved=repo.saveRecoveryRecord(next,expected,[&]{return allowed(actor,u"control.release");});if(!saved)return storageFailure(saved.error());return releaseResult(saved.value());
    }
    if(!existing||input.expectedRowVersion!=existing->rowVersion||QString::number(input.reviewVersion)!=existing->payload["reviewVersion"])
        return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_REVIEW_CHANGED");
    auto current=*existing;auto &p=current.payload;
    if(p["status"]!=QJsonValue("awaiting_approval")||p["requestedBy"]==actor.actorId)return rejected(ControlRecoveryOutcome::Forbidden,"CONTROL_RELEASE_INDEPENDENT_APPROVER_REQUIRED");
    const auto requester=recoveryActor(p["requestedActor"].toObject());const auto until=QDateTime::fromString(p["deadline"].toString(),Qt::ISODateWithMs);
    const QJsonValue approvedReview=p.value("reviewVersion"),approvedDigest=p.value("reviewSha256");
    auto actorsAuthorized=[&]{return until>now()&&allowed(requester,u"control.release")&&allowed(actor,u"control.release.approve");};
    auto authorized=[&]{
        if(!actorsAuthorized())return false;
        const auto live=repo.findRelease(project,operationId);
        return live&&live.value()&&!live.value()->archived&&live.value()->payload["reviewVersion"]==approvedReview
            &&live.value()->payload["reviewSha256"]==approvedDigest&&live.value()->rowVersion==current.rowVersion
            &&QStringList{"applying","node_released"}.contains(live.value()->payload["status"].toString());
    };
    if(!actorsAuthorized())return rejected(ControlRecoveryOutcome::Forbidden,"CONTROL_RELEASE_AUTHORIZATION_EXPIRED");
    if(p["evidence"]!=evidence)return rejected(ControlRecoveryOutcome::Conflict,"CONTROL_RELEASE_EVIDENCE_CHANGED");
    auto advance=[&](QString status,QString reason)->persistence::DbResult<ControlRecoveryRecord>{const auto version=current.rowVersion;++current.rowVersion;
        p["rowVersion"]=QString::number(current.rowVersion);p["status"]=std::move(status);p["reasonCode"]=std::move(reason);p["auditActorId"]=actor.actorId;
        return repo.saveRecoveryRecord(current,version,[&]{
            if(!actorsAuthorized())return false;const auto live=repo.findRelease(project,operationId);
            return live&&live.value()&&!live.value()->archived
                &&(live.value()->rowVersion==version||(live.value()->rowVersion==current.rowVersion&&live.value()->payload==current.payload))
                &&live.value()->payload["reviewVersion"]==approvedReview&&live.value()->payload["reviewSha256"]==approvedDigest;
        });};
    p["auditRequestId"]=input.auditRequestId;p["approvedBy"]=actor.actorId;p["approvedActor"]=recoveryActor(actor);auto written=advance("applying","CONTROL_RELEASE_APPLYING");if(!written)return storageFailure(written.error());
    QJsonObject receipt;
    const auto record=evidence["record"].toObject();
    bool priorApproval=record["releaseSha256"]==p["reviewSha256"];
    for(const auto &v:p["reviews"].toArray()){const auto prior=v.toObject();if(!prior["approvedBy"].toString().isEmpty()&&prior["reviewSha256"]==record["releaseSha256"])priorApproval=true;}
    if(record["released"].toBool()&&record["releaseId"]==operationId&&priorApproval)
        receipt={{"record",record},{"journalVersion",record["version"]},{"journalSha256",evidence["journalSha256"]},{"reconciled",true}};
    else receipt=exchange(command,{{"releaseId",operationId},{"reviewVersion",p["reviewVersion"]},{"expectedJournalVersion",evidence["journalVersion"]},
        {"expectedJournalSha256",evidence["journalSha256"]},{"releaseSha256",p["reviewSha256"]},{"deadline",p["deadline"]}},authorized);
    if(!controlReleaseReceiptMatchesReview(receipt,p)){
        auto saved=advance("reconciliation_required","CONTROL_RELEASE_RECONCILIATION_REQUIRED");if(!saved)return storageFailure(saved.error());return releaseResult(saved.value());
    }
    p["nodeReceipt"]=receipt;written=advance("node_released","CONTROL_RELEASE_NODE_PERSISTED");if(!written)return storageFailure(written.error());
    written=advance("completed","CONTROL_INTERLOCK_RELEASED_ORIGINAL_UNKNOWN");if(!written)return storageFailure(written.error());return releaseResult(written.value());
}
} // namespace powercommscada::control
