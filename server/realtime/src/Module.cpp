#include "powercommscada/realtime/Module.h"

namespace powercommscada::realtime {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("realtime"), {QStringLiteral("project")});
}
}
