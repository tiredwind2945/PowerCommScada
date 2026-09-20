#include "powercommscada/alarm/Module.h"

namespace powercommscada::alarm {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("alarm"),
                                   {QStringLiteral("realtime"), QStringLiteral("persistence")});
}
}
