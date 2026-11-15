#include "powercommscada/app/ProtocolEventAudit.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include <powercomm/forwardwire/ProtocolEvents.h>
#include <QDeadlineTimer>
namespace powercommscada::app {
namespace P=PowerComm::ForwardWire::ProtocolEvents;
bool prepareProtocolEventAudit(const QJsonObject &o,identity::audit::PreparedAuditEvent *out,QString *error){
    if(!out||!P::event(o))return false;
    const auto time=o["occurredTime"].toObject();bool ok=false;const auto seconds=time["seconds"].toString().toLongLong(&ok);
    // Keep original instant even when millisecond wall time cannot represent it.
    if(!ok||seconds< -62135596800LL||seconds>253402300799LL)return false;
    identity::audit::AuditEvent e;e.projectId=o["projectId"].toString();e.actorId="forward-runtime";e.moduleId="integration.forward.protocol";
    const auto phase=o["phase"].toString(),kind=o["kind"].toString();
    const bool failed=QSet<QString>{"error","failed","timed_out"}.contains(phase);
    const bool problem=failed||QSet<QString>{"disconnected","closed","inactive","admission_gap"}.contains(phase);
    e.action=kind=="gap"?"protocol.event.gap":problem?"protocol.event.problem":"protocol.event.observed";
    e.subjectType="channel";e.subjectId=o["channelId"].toString();e.outcome=failed?"failed":"success";
    e.occurredAtUtc=QDateTime::fromMSecsSinceEpoch(seconds*1000+time["nanos"].toInt()/1000000,Qt::UTC);
    e.context.sourceId=o["incidentId"].toString();e.context.commandId=o["commandId"].toString();e.context.configRevision=o["configRevision"].toString();e.context.requestId=o["requestId"].toString();e.context.reasonCode=o["reasonCode"].toString();
    e.details={{"nodeId",o["nodeId"]},{"channelGeneration",o["channelGeneration"]},{"phase",o["phase"]},{"protocol",o["protocol"]},
        {"sourceBootId",o["sourceId"]},{"sourceEventSequence",o["sourceSequence"]},{"protocolEventKind",o["kind"]},{"effectCertainty",o["effect"]},
        {"completionEvidence",o["evidence"]},{"sampledSeconds",time["seconds"]},{"sampledNanos",time["nanos"]},{"lostRecords",o["lostRecords"]}};
    return identity::audit::AuditWriter::prepare(std::move(e),out,error,o["eventId"].toString());
}
ProtocolEventPersister createProtocolEventPersister(AuditJournal::ReliableFactory factory){
    return [factory=std::move(factory)](const QJsonObject &batch){
        if(!P::batch(batch)||!factory)return false;
        QVector<identity::audit::PreparedAuditEvent> records;
        for(const auto &v:batch["events"].toArray()){identity::audit::PreparedAuditEvent r;if(!prepareProtocolEventAudit(v.toObject(),&r))return false;records.append(std::move(r));}
        // Construct/destroy the database connection on this bounded worker.
        QDeadlineTimer deadline(5000);auto sink=factory();if(!sink)return false;
        for(const auto &r:records)if(deadline.hasExpired()||sink(r)!=AuditJournal::Delivery::Committed)return false;
        return true;
    };
}
}
