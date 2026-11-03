#include "powercommscada/report/Module.h"
namespace powercommscada::report {app::ModuleDescriptor createModule(){return app::makeSkeletonModule(QStringLiteral("report"),{QStringLiteral("history"),QStringLiteral("alarm"),QStringLiteral("event"),QStringLiteral("identity")});}}
