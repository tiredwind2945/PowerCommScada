#include "powercommscada/equipment/Module.h"

namespace powercommscada::equipment {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("equipment"),
                                   {QStringLiteral("project"), QStringLiteral("persistence")});
}
}
