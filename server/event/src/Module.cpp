#include "powercommscada/event/Module.h"

namespace powercommscada::event {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("event"),
                                   {QStringLiteral("realtime"), QStringLiteral("persistence")});
}
}
