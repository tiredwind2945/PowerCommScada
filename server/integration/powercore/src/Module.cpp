#include "powercommscada/integration/powercore/Module.h"

namespace powercommscada::integration::powercore {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("integration.powercore"));
}
}
