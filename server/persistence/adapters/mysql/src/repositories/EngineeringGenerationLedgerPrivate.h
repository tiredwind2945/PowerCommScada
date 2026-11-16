#pragma once
// Internal transaction primitive: never expose until a cross-process recovery
// fence, fresh-ID authority, authorization and backup integration are wired.
#include "powercommscada/project/EngineeringGenerationOperation.h"
#include <QSqlDatabase>
#include <functional>

namespace powercommscada::persistence::mysql::generation_ledger {
using namespace powercommscada::project;
enum class Result { Applied, Replay, Terminal, Conflict, Forbidden, Invalid, StorageFailure, CommitUnknown };
using Authorize = std::function<bool()>;
using Epoch = std::function<QByteArray()>;
using CommitBody = std::function<bool(QSqlDatabase &)>;
enum class LegacyWriteDecision { Allowed, Reserved, StorageFailure };
// Call only inside an open transaction, after taking the project row lock and
// checking an existing legacy receipt for legitimate replay. All writers and
// registration must use that same lock. A missing/inaccessible table fails
// closed: this helper must not be wired before migration and fleet coordination.
LegacyWriteDecision guardLegacyWrite(QSqlDatabase &db, QStringView projectId, QStringView operationId);
// The caller must hold a trusted cross-process recovery fence until after
// commit, authenticate the exact session, and verify freshness proof for a
// missing operation. This primitive does not implement those guarantees.
Result change(QSqlDatabase &db, const EngineeringGenerationBinding &binding,
              const Authorize &authorize, const Epoch &epoch, bool registration,
              EngineeringGenerationState target, const EngineeringGenerationTerminal &terminal = {},
              const CommitBody &body = {}, const std::function<bool()> &proveFresh = {});
}
