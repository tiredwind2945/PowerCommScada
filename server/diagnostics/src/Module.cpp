#include "powercommscada/diagnostics/Module.h"

namespace powercommscada::diagnostics {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(
        QStringLiteral("diagnostics"),
        {QStringLiteral("identity"), QStringLiteral("integration.forward"),
         QStringLiteral("persistence")});
}
}
