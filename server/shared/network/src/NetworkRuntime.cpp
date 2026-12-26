#include "Internal.h"

#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <openssl/crypto.h>
#include <openssl/ssl.h>
#include <algorithm>
#include <thread>

namespace powercomm::network {
namespace detail {
namespace {
constexpr std::uint64_t upperBound(std::size_t index)
{
    return index <= 1000 ? index : 1000ULL << (index - 1000);
}
}

void Counters::record(Clock::time_point start)
{
    const auto duration = std::chrono::ceil<std::chrono::milliseconds>(Clock::now() - start).count();
    auto index = std::min<std::size_t>(1000, duration);
    while (index + 1 < histogram.size() && upperBound(index) < std::uint64_t(duration)) ++index;
    std::lock_guard lock(histogramMutex);
    ++histogram[index];
}

NetworkMetrics Counters::snapshot() const
{
    NetworkMetrics result{http, httpPeak, ws, wsPeak, requests, rx, tx, queued, queuedPeak,
                          rejected, timeouts, disconnected, inFlight, ioWait.mean(), appWait.mean()};
    std::lock_guard lock(histogramMutex);
    std::uint64_t total = 0;
    for (auto n : histogram) total += n;
    auto percentile = [&](std::uint64_t p) {
        std::uint64_t sum = 0;
        for (std::size_t i = 0; i < histogram.size(); ++i) {
            sum += histogram[i];
            if (sum >= (total * p + 99) / 100) return upperBound(i);
        }
        return upperBound(histogram.size() - 1);
    };
    result.p50Ms = percentile(50);
    result.p95Ms = percentile(95);
    result.p99Ms = percentile(99);
    return result;
}
} // namespace detail

using namespace detail;

struct ServerTls {
    net::ssl::context context{net::ssl::context::tls_server};
};

std::shared_ptr<ServerTls> makeServerTls(std::string_view certificatePem, std::string privateKeyPem)
{
    struct EraseKey {
        std::string &key;
        ~EraseKey() { OPENSSL_cleanse(key.data(), key.size()); }
    } erase{privateKeyPem};
    if (certificatePem.empty() || privateKeyPem.empty()) return {};
    try {
        auto tls = std::make_shared<ServerTls>();
        auto &context = tls->context;
        context.set_password_callback([](std::size_t, net::ssl::context::password_purpose) {
            return std::string{};
        });
        if (!SSL_CTX_set_min_proto_version(context.native_handle(), TLS1_3_VERSION)) return {};
        context.use_certificate_chain(net::buffer(certificatePem.data(), certificatePem.size()));
        context.use_private_key(net::buffer(privateKeyPem), net::ssl::context::pem);
        if (!SSL_CTX_check_private_key(context.native_handle())) return {};
        return tls;
    } catch (const std::exception &) {
        return {};
    }
}

struct NetworkRuntime::Impl {
    Service service;
    net::io_context io;
    net::executor_work_guard<net::io_context::executor_type> work{io.get_executor()};
    Tcp::acceptor listener{net::make_strand(io)};
    std::vector<std::thread> workers;
    std::uint16_t port = 0;

    void accept()
    {
        listener.async_accept(net::make_strand(io), [this](Error error, Tcp::socket socket) {
            if (!*service.alive) return;
            if (!error) {
                auto &stats = *service.counts;
                if (reserve(stats.http, 1, service.options.limits.maxHttp)) {
                    peak(stats.httpPeak, stats.http);
                    if (const auto &tls = service.options.tls)
                        startTls(service, std::move(socket), tls->context);
                    else startPlain(service, std::move(socket));
                } else {
                    ++stats.rejected;
                    socket.close(error);
                }
            }
            if (listener.is_open()) accept();
        });
    }

    void stop()
    {
        if (!service.alive->exchange(false)) return;
        port = 0;
        // Serialize cancellation with the last accepted socket. All connection
        // callbacks can drain without a round trip through the application.
        if (!workers.empty()) {
            net::post(listener.get_executor(), [this] {
                Error ignored;
                listener.close(ignored);
                std::lock_guard lock(service.mutex);
                for (const auto &connection : service.connections) connection->cancel();
                work.reset();
            });
            for (auto &worker : workers) worker.join();
            workers.clear();
        } else {
            Error ignored;
            listener.close(ignored);
        }
        service.options = {};
    }
    ~Impl() { stop(); }
};

NetworkRuntime::NetworkRuntime() = default;
NetworkRuntime::~NetworkRuntime() = default;

bool NetworkRuntime::listen(const std::string &address, std::uint16_t port,
                            ListenerOptions options, std::string &error)
{
    if (boundPort()) {
        error = "Listener is already active";
        return false;
    }
    if (!options.request || !options.post || options.limits.headerBytes < 64 ||
        options.limits.headerBytes > 1024 * 1024 || options.limits.threads > 64) {
        error = "Invalid listener options";
        return false;
    }
    try {
        auto runtime = std::make_unique<Impl>();
        const Tcp::endpoint endpoint(net::ip::make_address(address), port);
        auto &acceptor = runtime->listener;
        acceptor.open(endpoint.protocol());
#ifndef _WIN32
        acceptor.set_option(Tcp::acceptor::reuse_address(true));
#endif
        acceptor.bind(endpoint);
        acceptor.listen();
        runtime->port = acceptor.local_endpoint().port();
        const unsigned count = options.limits.threads ? options.limits.threads
            : std::clamp(std::thread::hardware_concurrency(), 2u, 8u);
        runtime->service.options = std::move(options);
        runtime->accept();
        runtime->workers.reserve(count);
        for (unsigned i = 0; i < count; ++i)
            runtime->workers.emplace_back([p = runtime.get()] { p->io.run(); });
        impl_ = std::move(runtime);
        return true;
    } catch (const std::exception &) {
        error = "Network listener could not start. Check address, port and TLS settings.";
        return false;
    }
}

void NetworkRuntime::stop() { if (impl_) impl_->stop(); }
std::uint16_t NetworkRuntime::boundPort() const { return impl_ ? impl_->port : 0; }
NetworkMetrics NetworkRuntime::metrics() const {
    return impl_ ? impl_->service.counts->snapshot() : NetworkMetrics{};
}
} // namespace powercomm::network
