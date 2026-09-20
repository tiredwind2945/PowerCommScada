#include "powercommscada/persistence/Module.h"

namespace powercommscada::persistence {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("persistence"));
}
}
