#pragma once
// Isolated adapter for exercising the production-private transaction code.
// Freshness and the epoch fence are simulated, not production authority.
#include "../../server/persistence/adapters/mysql/src/repositories/EngineeringGenerationLedgerPrivate.h"

namespace generation_fixture {
using powercommscada::persistence::mysql::generation_ledger::Result;
using powercommscada::persistence::mysql::generation_ledger::Authorize;
using powercommscada::persistence::mysql::generation_ledger::Epoch;
using powercommscada::persistence::mysql::generation_ledger::CommitBody;
using namespace powercommscada::project;
inline Result change(QSqlDatabase &db, const EngineeringGenerationBinding &binding,
                     const Authorize &authorize, const Epoch &epoch, bool registration,
                     EngineeringGenerationState target,
                     const EngineeringGenerationTerminal &terminal = {}, const CommitBody &body = {}) {
    return powercommscada::persistence::mysql::generation_ledger::change(
        db, binding, authorize, epoch, registration, target, terminal, body, [] { return true; });
}
}
