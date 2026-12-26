#include "Session.h"

namespace powercomm::network::detail {
void startPlain(Service &service, Tcp::socket socket)
{
    std::make_shared<Session<Tcp::socket>>(service, std::move(socket))->start();
}
} // namespace powercomm::network::detail
