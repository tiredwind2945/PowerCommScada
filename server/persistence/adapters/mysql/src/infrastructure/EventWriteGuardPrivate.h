#pragma once

#include "HistoryRetentionPrivate.h"

namespace powercommscada::persistence::mysql::event_storage {

// On success the caller owns an open transaction, with no stream state read
// yet. Serialize bootstrap (creation of streams/checkpoints) with cleanup.
// Ordinary writes take shared protection against retention changes, then lock
// their own raw head, stream and checkpoint in the same order as the reader.
inline DbResult<void> beginEventWrite(QSqlDatabase &db, bool bootstrap,
                                      history_retention::AppendGuardTiming &timing)
{
    const auto unavailable = [] {
        return DbResult<void>::failure({DbErrorCode::Unavailable,
            QStringLiteral("事件持久化事务未启动"), QStringLiteral("EVENT_WRITE_BEGIN_FAILED"), true});
    };
    if (!db.transaction()) return unavailable();
    if (!bootstrap) {
        const auto shared = timing.acquire(db);
        if (shared) return shared;
        // Never upgrade a shared/gap lock. Only a legitimately missing guard
        // can restart; a bad guard, a timeout or an unknown write cannot.
        if (!db.rollback()) { db.close(); return unavailable(); }
        if (shared.error().diagnosticCode != u"HISTORY_RETENTION_GUARD_MISSING")
            return shared;
        if (!db.transaction()) return unavailable();
    }
    const auto exclusive = history_retention::lockGuard(db);
    if (!exclusive && !db.rollback()) db.close();
    return exclusive;
}

} // namespace powercommscada::persistence::mysql::event_storage
