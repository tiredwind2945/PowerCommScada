#pragma once
#include "powercommscada/project/RcdInspection.h"
namespace powercommscada::app {
// Isolated helper protocol is internal to the server executable.
int rcdInspectorMain();
project::RcdInspectionResult runRcdInspector(const QByteArray &input);
}
