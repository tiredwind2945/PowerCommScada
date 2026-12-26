#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace powercomm::network {

using Headers = std::vector<std::pair<std::string, std::string>>;
struct HttpRequest {
    std::string method, target, peerAddress;
    Headers headers; // lowercase keys, original order and duplicates preserved
    std::string body;
    bool upgrade = false;
};

// Immutable storage shared by a reply, the serializer and any outstanding
// write. The container must own its contiguous bytes for its entire lifetime.
class SharedBytes {
public:
    SharedBytes() = default;
    SharedBytes(std::string bytes)
        : SharedBytes(std::make_shared<const std::string>(std::move(bytes))) {}
    SharedBytes(const char *text) : SharedBytes(std::string(text)) {}

    template<class Container>
    explicit SharedBytes(const std::shared_ptr<const Container> &owner)
    {
        if (owner && owner->size()) {
            data_ = std::shared_ptr<const char>(owner, owner->data());
            size_ = static_cast<std::size_t>(owner->size());
        }
    }

    const char *data() const noexcept { return data_ ? data_.get() : ""; }
    std::size_t size() const noexcept { return data_ ? size_ : 0; }

private:
    std::shared_ptr<const char> data_;
    std::size_t size_ = 0;
};

struct HttpResponse {
    int status = 200;
    std::string contentType = "application/json; charset=utf-8";
    SharedBytes body;
    Headers headers;
};

class WebSocket {
public:
    virtual ~WebSocket() = default;
    virtual bool sendText(SharedBytes message) = 0;
    virtual std::size_t queuedBytes() const = 0;
    virtual void close(std::uint16_t code = 1000, std::string reason = {}) = 0;
    // Replace unstarted application frames with one terminal notice. A write
    // already in progress still counts towards both caps. Abort wins at any time.
    virtual void closeWithText(SharedBytes notice, std::size_t maxQueuedBytes) = 0;
    virtual void abort() = 0;
};
struct WebSocketCallbacks {
    std::function<void(std::shared_ptr<WebSocket>)> opened;
    std::function<void(std::string)> text;
    std::function<void()> disconnected;
    std::size_t maxQueuedBytes = 1024 * 1024;
    std::chrono::seconds lifetime{0}; // zero means no absolute lifetime limit
};

// A single-use, thread-safe handle. Sending commits to the connection queue
// before returning. Destruction without replying terminates that request.
class Reply {
public:
    virtual ~Reply() = default;
    virtual bool send(HttpResponse response) = 0;
    virtual bool upgrade(WebSocketCallbacks callbacks) = 0;
    virtual bool active() const = 0;
};

struct NetworkLimits {
    unsigned threads = 0; // zero selects hardware concurrency bounded to [2,8]
    std::size_t maxHttp = 256, maxWebSockets = 64;
    std::size_t headerBytes = 64 * 1024;
    std::size_t bodyBytes = 384 * 1024 * 1024;
    std::size_t inFlightBytes = 512 * 1024 * 1024;
    std::size_t maxQueuedMessages = 256;
    std::chrono::seconds idle{30}, handshake{5};
    bool strictHttp = false; // HTTP/1.1, explicit length, unique headers, close after response
};
// An opaque, ready-to-use server context. Validate credentials before starting
// application workers or opening stores. Validation failures return nullptr.
struct ServerTls;
std::shared_ptr<ServerTls> makeServerTls(std::string_view certificatePem, std::string privateKeyPem);

struct ListenerOptions {
    NetworkLimits limits;
    std::shared_ptr<ServerTls> tls; // empty for plain HTTP
    // All callbacks below run on the application thread except bodyLimit and post.
    // post must queue the function asynchronously on that thread.
    std::function<void(std::function<void()>)> post;
    std::function<void(HttpRequest, std::shared_ptr<Reply>)> request;
    // Pure, thread-safe lookup by method and raw origin-form target (including query).
    std::function<std::size_t(std::string_view, std::string_view)> bodyLimit;
    // Parser/limit failures. Codes are INVALID_REQUEST, HEADERS_TOO_LARGE,
    // PAYLOAD_TOO_LARGE, QUEUE_FULL, INVALID_TICKET or UPGRADE_REJECTED.
    std::function<HttpResponse(int, std::string)> error;
};

struct NetworkMetrics {
    std::uint64_t activeHttp{}, peakHttp{}, activeWebSockets{}, peakWebSockets{};
    std::uint64_t requests{}, bytesRead{}, bytesWritten{}, queuedBytes{}, peakQueuedBytes{};
    std::uint64_t rejected{}, timeouts{}, disconnected{}, inFlightBytes{};
    std::uint64_t ioWaitUs{}, applicationWaitUs{}, p50Ms{}, p95Ms{}, p99Ms{};
};

class NetworkRuntime final {
public:
    NetworkRuntime();
    ~NetworkRuntime();
    NetworkRuntime(const NetworkRuntime &) = delete;
    NetworkRuntime &operator=(const NetworkRuntime &) = delete;
    bool listen(const std::string &address, std::uint16_t port, ListenerOptions options, std::string &error);
    void stop();
    std::uint16_t boundPort() const;
    NetworkMetrics metrics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace powercomm::network
