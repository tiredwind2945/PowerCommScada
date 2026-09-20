#include "powercommscada/project/Module.h"

namespace powercommscada::project {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("project"), {QStringLiteral("persistence")});
}
}
