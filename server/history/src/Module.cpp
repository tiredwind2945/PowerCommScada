#include "powercommscada/history/Module.h"

namespace powercommscada::history {
app::ModuleDescriptor createModule()
{
    return app::makeSkeletonModule(QStringLiteral("history"),
                                   {QStringLiteral("realtime"), QStringLiteral("persistence")});
}
}
