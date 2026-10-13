#pragma once
#include <QString>

namespace powercommscada::identity::audit {
/// Only server-derived correlation identifiers. Never include bearer tokens or headers.
struct AuditContext {
    QString requestId;
    QString sessionId;
    QString sourceId;
    QString reasonCode;
    QString taskId;
    QString commandId;
    QString configRevision;
    quint64 authzVersion = 0;
};
bool validateAuditContext(const AuditContext &context, QString *error = nullptr);
} // namespace powercommscada::identity::audit
