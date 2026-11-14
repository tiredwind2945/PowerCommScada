#pragma once
#include "powercommscada/identity/audit/AuditRetention.h"
#include <QUuid>
namespace audit_query_fixture {
inline powercommscada::identity::audit::AuditRetentionArchive archive(int count=7){
    using namespace powercommscada::identity::audit;
    AuditRetentionArchive a;a.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);a.targetSha256=QByteArray(64,'a');
    a.capturedAtUtc=QDateTime::fromString("2026-11-14T00:00:00.000Z",Qt::ISODateWithMs);
    a.policy={false,{{"operation",1},{"event",1},{"security",1},{"performance",1},{"network",1},{"system",1}},1000,0};
    const auto start=QDateTime::fromString("2025-01-01T00:00:00.000Z",Qt::ISODateWithMs);
    for(int i=0;i<count;++i){
        AuditEvent e;e.projectId=i==1||i==5?QString{}:i==2?QString("project-b"):QString("project-a");
        e.actorId=i==2?"other":"system";e.action=i==1?"performance.http.slow":i==2?"network.channel.problem":i==3?"network.channel.window.warning":i==5?"future.unknown.action":"network.channel.window";
        e.moduleId=i==1?"performance":"integration.forward.network";e.subjectType="channel";e.subjectId="channel-a";
        e.outcome=i==1?"failed":"success";e.occurredAtUtc=start.addMSecs(i==0?0:i<4?1000:i==4||i==5?2000:3000);
        e.context.requestId="request-shared";e.context.taskId="task-a";e.context.commandId="command-a";
        e.context.reasonCode="sample_window";e.context.sourceId="source-a";e.context.configRevision="revision-a";
        e.details={{"sampledSeconds","-9223372036854775808"},{"sampledNanos",999999999},{"receivedBytes","18446744073709551615"},
            {"currentDisplayName",QString::fromUtf8("通道采样核查")}};
        StoredAuditEvent r;r.sequence=9007199254740993ULL+quint64(i);
        if(!AuditWriter::prepare(e,&r.record,nullptr,QString("archive-row-%1").arg(i)))return {};
        a.records.push_back(std::move(r));
    }
    a.scannedThrough=a.records.isEmpty()?0:a.records.last().sequence;return a;
}
}
