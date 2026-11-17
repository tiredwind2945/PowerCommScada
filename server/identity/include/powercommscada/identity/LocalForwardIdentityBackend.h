#pragma once

#include "powercommscada/identity/IdentityBackend.h"
#include <memory>

namespace powercommscada::identity {
// Create and use only on the bounded authentication worker's owner thread.
// Identity and sessions exist only for this process lifetime.
std::unique_ptr<IIdentityBackend> createLocalForwardIdentityBackend();
}
