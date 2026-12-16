#include "powercommscada/integration/forward/ForwardControlSession.h"
#include <QUuid>
#include <QCryptographicHash>

namespace powercommscada::integration::forward_ {
using control::ControlStatus;
using Decision=ForwardControlSession::Decision;

ForwardControlSession::ForwardControlSession(ForwardControlAdmission &admission,control::ControlService &service,
    control::IControlRepository &repository)
    : m_admission(admission),m_service(service),m_repository(repository) {}

bool ForwardControlSession::samePeer(const ForwardControlPeer &a,const ForwardControlPeer &b){
    return a.upstreamId==b.upstreamId&&a.actor.actorId==b.actor.actorId
        &&a.actor.sessionId==b.actor.sessionId&&a.actor.authzVersion==b.actor.authzVersion;
}
bool ForwardControlSession::matches(QStringView session,QStringView point,control::ControlAction action,
    const control::ControlParameter &parameter,const Operation &operation) const{
    const auto current=m_admission.peer(session);
    return current&&samePeer(*current,operation.peer)&&operation.point==point&&operation.action==action&&operation.parameter==parameter;
}
Decision ForwardControlSession::select(QStringView session,QStringView point,control::ControlAction action,
    const QDateTime &deadline,const QDateTime &now,control::ControlParameter parameter,
    QStringView authenticatedOperationId){
    const auto key=session.toString();
    const auto actor=m_admission.peer(session);
    if(!actor||m_operations.contains(key)||m_operations.size()>=control::MaximumPendingControlCommands)
        return Decision::Rejected;
    const bool gateway=!authenticatedOperationId.isEmpty();
    if(gateway&&!control::isControlIdentifier(authenticatedOperationId))return Decision::Rejected;
    const auto operationId=gateway?QStringLiteral("g.")+QString::fromLatin1(QCryptographicHash::hash(
        authenticatedOperationId.toUtf8(),QCryptographicHash::Sha256).toHex().left(62))
        :QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto admitted=m_admission.submit(session,
        {point.toString(),action,operationId,deadline,parameter,gateway},now);
    if(!admitted.succeeded())return Decision::Rejected;
    const auto &c=*admitted.command;
    if(c.actor.actorId!=actor->actor.actorId||c.actor.sessionId!=actor->actor.sessionId
        ||c.actor.authzVersion!=actor->actor.authzVersion
        ||(c.status!=ControlStatus::Ready&&c.status!=ControlStatus::AwaitingApproval))
        return Decision::Rejected;
    m_operations.insert(key,Operation{*actor,point.toString(),c.projectId,c.commandId,action,std::move(parameter)});
    // Select acknowledges local admission only. Dispatch never auto-approves.
    return Decision::Accepted;
}
Decision ForwardControlSession::execute(QStringView session,QStringView point,control::ControlAction action,const QDateTime &now,
    control::ControlParameter parameter){
    auto it=m_operations.find(session.toString());
    if(it==m_operations.end()||it->executing||!matches(session,point,action,parameter,*it))return Decision::Rejected;
    const auto found=m_repository.findCommand(it->project,it->id);
    if(!found)return Decision::NoReply;
    if(!found.value()||found.value()->status!=ControlStatus::Ready){
        // The transport consumes an execute attempt once; don't leave a selection
        // eligible for later execution if a reviewer approves after the attempt.
        abandon(session,now);
        return Decision::Rejected;
    }
    it->executing=true;
    const auto result=m_service.dispatch(it->project,it->id,found.value()->rowVersion,now);
    if(!result.succeeded())return Decision::NoReply; // Commit/send outcome may be unknown.
    if(result.command->status==ControlStatus::Sent)return Decision::Pending;
    const bool notSent=result.command->status==ControlStatus::Rejected||result.command->status==ControlStatus::Expired;
    if(notSent)m_operations.remove(session.toString());
    return notSent?Decision::Rejected:Decision::NoReply;
}
Decision ForwardControlSession::executeDirect(QStringView session,QStringView point,control::ControlAction action,
    const QDateTime &deadline,const QDateTime &now,control::ControlParameter parameter,const std::function<bool()> &permit){
    const auto allowed=[&]{try{return permit&&permit();}catch(...){return false;}};
    if(!allowed())return Decision::NoReply;
    // Reuse admission (journal, permissions, ranges, interlocks) without
    // creating a protocol selection or granting any additional authority.
    const auto admitted=select(session,point,action,deadline,now,parameter);
    if(admitted!=Decision::Accepted)return admitted;
    if(!allowed()){
        abandon(session,QDateTime::currentDateTimeUtc());
        return Decision::NoReply;
    }
    return execute(session,point,action,QDateTime::currentDateTimeUtc(),std::move(parameter));
}
Decision ForwardControlSession::cancel(QStringView session,QStringView point,control::ControlAction action,const QDateTime &now,
    control::ControlParameter parameter){
    const auto it=m_operations.constFind(session.toString());
    if(it==m_operations.cend()||it->executing||!matches(session,point,action,parameter,*it))return Decision::Rejected;
    const auto operation=*it;
    m_operations.remove(session.toString());
    const auto found=m_repository.findCommand(operation.project,operation.id);
    if(!found)return Decision::NoReply;
    if(!found.value())return Decision::Rejected;
    const auto result=m_service.cancel(operation.project,operation.id,found.value()->rowVersion,operation.peer.actor,now);
    return result.succeeded()&&result.command->status==ControlStatus::Cancelled?Decision::Accepted:Decision::NoReply;
}
Decision ForwardControlSession::receipt(QStringView session,QStringView project,QStringView id,quint64 generation,
    ControlStatus status,const QDateTime &now){
    const auto it=m_operations.constFind(session.toString());
    if(it==m_operations.cend()||!it->executing||it->project!=project||it->id!=id)return Decision::NoReply;
    const auto operation=*it;
    const auto result=m_service.receipt(project,id,generation,status,{},now);
    if(!result.succeeded())return Decision::NoReply;
    m_operations.remove(session.toString());
    const auto &c=*result.command;
    const auto current=m_admission.peer(session);
    if(!current||!samePeer(*current,operation.peer))return Decision::NoReply;
    if(c.status==ControlStatus::ProtocolCompleted
        ||(c.status==ControlStatus::Sent&&c.feedbackEvidence&&c.feedbackEvidence->protocolCompletedAtUtc.isValid()))
        return Decision::Accepted;
    return c.status==ControlStatus::Rejected?Decision::Rejected:Decision::NoReply;
}
void ForwardControlSession::abandon(QStringView session,const QDateTime &now){
    const auto key=session.toString();
    const auto it=m_operations.constFind(key);
    if(it==m_operations.cend())return;
    const auto operation=*it;
    m_operations.remove(key);
    const auto found=m_repository.findCommand(operation.project,operation.id);
    if(!found||!found.value())return;
    const auto &c=*found.value();
    if(c.status==ControlStatus::Sent&&(!c.feedbackEvidence||!c.feedbackEvidence->protocolCompletedAtUtc.isValid()))
        m_service.receipt(c.projectId,c.commandId,c.executionGeneration,ControlStatus::ResultUnknown,"COMMAND_RESULT_UNKNOWN",now);
    else if(c.status==ControlStatus::Ready||c.status==ControlStatus::AwaitingApproval)
        m_service.cancel(c.projectId,c.commandId,c.rowVersion,operation.peer.actor,now);
}
}
