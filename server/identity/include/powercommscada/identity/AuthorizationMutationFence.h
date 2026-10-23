#pragma once
#include <functional>
#include <memory>

namespace powercommscada::identity {
/// The owner closes sensitive egress before returning the token. Destruction
/// schedules authoritative reload; it must not blindly reopen an old snapshot.
/// A configured fence returning null refuses the mutation.
using AuthorizationMutationFence = std::function<std::shared_ptr<void>()>;
}
