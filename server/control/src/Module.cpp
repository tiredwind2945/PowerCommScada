#include "powercommscada/control/Module.h"

namespace powercommscada::control {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(
        QStringLiteral("control"),
        {QStringLiteral("identity"), QStringLiteral("project"), QStringLiteral("realtime"),
         QStringLiteral("integration.forward"), QStringLiteral("persistence")});
}
}
