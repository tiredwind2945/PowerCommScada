#pragma once
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/statistics/StatisticsPlan.h"
#include <QSqlDatabase>

namespace powercommscada::persistence::mysql {
// Set only for the normal single-node, monolithic publication path. The draft
// may be checked without a session. A frozen run requires actual V2 admission.
struct PumpPublicationInput {
    QStringView node;
    QByteArrayView model;
    bool negotiatedV2 = false;
    std::optional<statistics::Plan> *frozen = nullptr;
};
DbResult<void> validatePumpPublication(QSqlDatabase &, const equipment::EquipmentDirectory &,
    QStringView revision, const PumpPublicationInput &);
DbResult<bool> pumpStatisticsRequested(QSqlDatabase &, QStringView revision);
DbResult<void> installPublishedPumpRun(QSqlDatabase &, const statistics::Plan &);
}
