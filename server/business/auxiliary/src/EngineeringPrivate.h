#pragma once

#include "powercommscada/business/auxiliary/EngineeringPlanner.h"

namespace powercommscada::business::auxiliary {

bool completeAuxiliaryRuntime(const project::EngineeringSnapshot &, const QJsonObject &,
    const QJsonArray &, const QStringList &, project::EngineeringProjection *, QJsonArray *);
bool completeAuxiliaryLayout(const project::EngineeringSnapshot &, const QJsonObject &,
    const QJsonArray &, project::EngineeringProjection *, QJsonArray *);
bool completeAuxiliarySchematic(const project::EngineeringSnapshot &, const QJsonObject &,
    const QJsonArray &, project::EngineeringProjection *, QJsonArray *);

} // namespace powercommscada::business::auxiliary
