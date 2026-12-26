#include "Session.h"

namespace powercomm::network::detail {
void startTls(Service &service, Tcp::socket socket, net::ssl::context &context)
{
    std::make_shared<Session<net::ssl::stream<Tcp::socket>>>(service, std::move(socket), context)->start();
}
} // namespace powercomm::network::detail
