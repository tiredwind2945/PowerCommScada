#pragma once
#include "powercommscada/app/AuditJournal.h"
namespace powercommscada::app {
bool prepareProtocolEventAudit(const QJsonObject &,identity::audit::PreparedAuditEvent *,QString *error=nullptr);
using ProtocolEventPersister=std::function<bool(const QJsonObject &)>;
ProtocolEventPersister createProtocolEventPersister(AuditJournal::ReliableFactory);
}
