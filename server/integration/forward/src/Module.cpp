#include "powercommscada/integration/forward/Module.h"

namespace powercommscada::integration::forward_ {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("integration.forward"));
}
}
