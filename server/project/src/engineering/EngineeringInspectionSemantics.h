#pragma once
#include "powercommscada/project/EngineeringInspection.h"
namespace powercommscada::project {
// Runs only after structural checkpoints cover every file. Changes are applied
// to the caller's uncommitted task copy; interruption discards the entire step.
bool inspectEngineeringInputSemantics(EngineeringInspectionTask &,const QJsonObject &,const std::function<bool()> &cancelled,const std::function<void(QJsonObject)> &rowSink={},int onlyFile=-1);
}
