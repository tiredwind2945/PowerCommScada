#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include <QSqlDatabase>

namespace powercommscada::persistence::mysql {

// The caller owns the transaction and serializes edits to this revision.
// Check every drawing against the same point, channel and equipment state.
DbResult<void> validateScreenPublication(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId);

} // namespace powercommscada::persistence::mysql
