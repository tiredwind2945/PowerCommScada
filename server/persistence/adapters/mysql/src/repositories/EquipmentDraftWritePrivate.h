#pragma once

#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/DbContracts.h"

#include <QSqlDatabase>
#include <functional>

namespace powercommscada::persistence::mysql {

// Non-null only inside the screen repository's already open transaction.
// The caller owns the connection, validates all final scenes and commits once.
struct WiringBatchWrite {
    QByteArray requestSha256;
    bool restoring = false;
    qsizetype screenCount = 0;
    QJsonObject before;
    equipment::EquipmentDirectory after;
};

DbResult<equipment::EquipmentSaveResult> writeEquipmentDraft(
    QSqlDatabase &db, const equipment::EquipmentDirectoryRecord &candidate,
    quint64 expectedDirectoryRowVersion, quint64 expectedRevisionRowVersion,
    QStringView operationId, QStringView actorUserId,
    const std::function<bool()> &authorize, WiringBatchWrite *batch);

} // namespace powercommscada::persistence::mysql
