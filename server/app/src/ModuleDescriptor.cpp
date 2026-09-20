#include "powercommscada/app/ModuleDescriptor.h"

#include <utility>

namespace powercommscada::app {

ModuleDescriptor makeSkeletonModule(QString id, QStringList dependencies)
{
    ModuleDescriptor descriptor;
    descriptor.id = std::move(id);
    descriptor.dependencies = std::move(dependencies);
    descriptor.maturity = ModuleMaturity::Skeleton;
    return descriptor;
}

}  // namespace powercommscada::app
