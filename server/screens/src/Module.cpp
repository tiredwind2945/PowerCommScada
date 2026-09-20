#include "powercommscada/screens/Module.h"

namespace powercommscada::screens {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(
        QStringLiteral("screens"),
        {QStringLiteral("project"), QStringLiteral("equipment"), QStringLiteral("persistence")});
}
}
