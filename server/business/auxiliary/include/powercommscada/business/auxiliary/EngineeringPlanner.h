#pragma once

#include "powercommscada/project/EngineeringSetup.h"

namespace powercommscada::business::auxiliary {

project::EngineeringPlan planAuxiliaryLocations(const project::EngineeringSnapshot &snapshot,
    const QJsonArray &pdfDocuments, const QString &stationId, const QJsonArray &selectedPages = {});

// PDF evidence is supplied only by the server-owned, isolated reader.
project::EngineeringPlan planAuxiliaryStructure(const project::EngineeringSnapshot &snapshot,
    const QJsonArray &pdfDocuments, const QStringList &defaultNodeIds = {},
    bool regenerateLayout = false);

} // namespace powercommscada::business::auxiliary
