#include "powercommscada/app/ForwardConnectionJournal.h"
#include <utility>

namespace powercommscada::app {
namespace { using Event = identity::audit::AuditEvent; }
Event ForwardConnectionJournal::event(const QString &generation, const QString &project,
    const QString &revision, const QString &node, const ForwardNodeConnectionObservation &o)
{
    Event e;
    if (project.isEmpty() || node.isEmpty() || generation.isEmpty() || !o.sessionEpoch
        || !o.observedTime.isValid() || o.status==ForwardNodeConnectionObservation::Status::Unknown) return e;
    e.projectId=project; e.actorId="scada-runtime"; e.moduleId="integration.forward";
    e.action="forward.connection.observed"; e.subjectType="node"; e.subjectId=node;
    e.outcome="success"; e.occurredAtUtc=o.observedTime.toUTC();
    e.context.sourceId=generation; e.context.configRevision=revision;
    e.context.requestId="epoch:"+QString::number(o.sessionEpoch);
    const bool connected=o.status==ForwardNodeConnectionObservation::Status::Connected;
    e.context.reasonCode=connected?QStringLiteral("admitted")
        :integration::forward_::forwardSessionCloseReasonName(o.disconnectReason);
    if (!connected && e.context.reasonCode.isEmpty()) e.context.reasonCode="unknown";
    e.details={{"nodeId",node},{"phase",connected?"connected":"disconnected"}};
    return e;
}
ForwardConnectionJournal::ForwardConnectionJournal(Factory factory)
    :AuditJournal(std::move(factory),QStringLiteral("integration.forward"),QStringLiteral("forward.connection.journal")) {}
ForwardConnectionJournal::ForwardConnectionJournal(ReplayableMemory delivery)
    :AuditJournal(std::move(delivery),QStringLiteral("integration.forward"),QStringLiteral("forward.connection.journal")) {}
ForwardConnectionJournal::ForwardConnectionJournal(ReliableFactory factory,AuditSpool::Options options)
    :AuditJournal(std::move(factory),std::move(options),QStringLiteral("integration.forward"),QStringLiteral("forward.connection.journal")) {}
bool ForwardConnectionJournal::observe(const QString &project,const QString &revision,
    const QString &node,const ForwardNodeConnectionObservation &observation)
{
    return append(event(generation(),project,revision,node,observation));
}
std::unique_ptr<ForwardConnectionJournal> createForwardConnectionJournal(
    AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,AppConfig::AuditJournalSettings spool)
{
    if(!spool.directory.isEmpty())return std::make_unique<ForwardConnectionJournal>(
        createMySqlReliableAuditSinkFactory(std::move(settings),std::move(secrets)),
        AuditSpool::Options{spool.directory+"/connections",spool.instanceId,"connections",spool.maximumBytes});
    return std::make_unique<ForwardConnectionJournal>(createMySqlAuditSinkFactory(std::move(settings),std::move(secrets)));
}
}
