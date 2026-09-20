#include "powercommscada/identity/Module.h"

namespace powercommscada::identity {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("identity"), {QStringLiteral("persistence")});
}
}
