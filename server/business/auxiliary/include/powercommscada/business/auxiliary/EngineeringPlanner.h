#pragma once

#include "powercommscada/project/EngineeringSetup.h"

namespace powercommscada::business::auxiliary {

// PDF evidence is supplied only by the server-owned, isolated reader.
project::EngineeringPlan planAuxiliaryStructure(const project::EngineeringSnapshot &snapshot,
    const QJsonArray &pdfDocuments, const QStringList &defaultNodeIds = {},
    bool regenerateLayout = false);

} // namespace powercommscada::business::auxiliary
