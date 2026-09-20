#include "powercommscada/rules/Module.h"

namespace powercommscada::rules {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("rules"),
                                   {QStringLiteral("realtime"), QStringLiteral("control")});
}
}
