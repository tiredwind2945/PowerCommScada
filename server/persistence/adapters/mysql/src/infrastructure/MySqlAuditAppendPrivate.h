#pragma once

#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"

namespace powercommscada::persistence::mysql::audit_storage {
// Only for the two audit append paths. Requires a verified record and an
// active transaction. The owner must fence retirement before committing.
DbResult<quint64> insertVerifiedRow(QSqlDatabase &database,
                                   const identity::audit::PreparedAuditEvent &record);
}
