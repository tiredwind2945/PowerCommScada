#pragma once
#include "powercommscada/app/AuditJournal.h"
#include "powercommscada/app/ForwardNodeConnectionMonitor.h"
#include <memory>

namespace powercommscada::app {
// Runtime observations use the existing shared audit archive, never alarm state.
class ForwardConnectionJournal final : public AuditJournal {
public:
    explicit ForwardConnectionJournal(Factory factory);
    explicit ForwardConnectionJournal(ReplayableMemory delivery);
    ForwardConnectionJournal(ReliableFactory factory,AuditSpool::Options options);
    bool observe(const QString &project, const QString &revision, const QString &node,
                 const ForwardNodeConnectionObservation &observation);
    static identity::audit::AuditEvent event(const QString &generation, const QString &project,
        const QString &revision, const QString &node, const ForwardNodeConnectionObservation &observation);
};
std::unique_ptr<ForwardConnectionJournal> createForwardConnectionJournal(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets,
    AppConfig::AuditJournalSettings spool={});
}
