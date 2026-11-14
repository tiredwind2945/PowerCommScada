#pragma once
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/persistence/DbContracts.h"
#include <optional>
class QSqlDatabase;
namespace powercommscada::persistence::mysql {
/// Shared infrastructure checks compact permanent retirement evidence before a retry.
DbResult<std::optional<quint64>> retiredAuditSequence(QSqlDatabase &database,
    const identity::audit::PreparedAuditEvent &record);
/// Infrastructure only: caller owns an active transaction on its thread-bound connection.
/// Does not begin/commit a transaction or expose handles to the business layer.
DbResult<quint64> appendAuditWithinTransaction(QSqlDatabase &database,
    const identity::audit::AuditEvent &event);
DbResult<quint64> appendPreparedAuditWithinTransaction(QSqlDatabase &database,
    const identity::audit::PreparedAuditEvent &event);
} // namespace powercommscada::persistence::mysql
