#pragma once

#include <powercomm/network/NetworkRuntime.h>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>

#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <optional>
#include <unordered_set>

namespace powercomm::network::detail {
namespace net = boost::asio;
using Tcp = net::ip::tcp;
using Clock = std::chrono::steady_clock;
using Error = boost::system::error_code;
using Counter = std::atomic<std::uint64_t>;

inline void peak(Counter &high, std::uint64_t value)
{
    auto old = high.load();
    while (old < value && !high.compare_exchange_weak(old, value)) {}
}

inline bool reserve(Counter &current, std::size_t amount, std::size_t limit)
{
    auto old = current.load();
    do {
        if (amount > limit || old > limit - amount) return false;
    } while (!current.compare_exchange_weak(old, old + amount));
    return true;
}

struct WaitTime {
    Counter total{0}, count{0};
    void observe(Clock::time_point start) {
        total += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
        ++count;
    }
    std::uint64_t mean() const {
        auto n = count.load();
        return n ? total.load() / n : 0;
    }
};

struct Counters {
    Counter http{0}, httpPeak{0}, ws{0}, wsPeak{0}, requests{0}, rx{0}, tx{0};
    Counter queued{0}, queuedPeak{0}, rejected{0}, timeouts{0}, disconnected{0}, inFlight{0};
    WaitTime ioWait, appWait;
    // Millisecond buckets through one second, then progressively wider buckets.
    std::array<std::uint64_t, 1012> histogram{};
    mutable std::mutex histogramMutex;
    void record(Clock::time_point start);
    NetworkMetrics snapshot() const;
};

class Connection {
public:
    virtual ~Connection() = default;
    virtual void cancel() = 0;
};

// Only the I/O workers own connections. A queued application callback can
// outlive a listener, but never owns its executor, SSL context or socket.
struct Service {
    ListenerOptions options;
    std::shared_ptr<Counters> counts = std::make_shared<Counters>();
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    std::mutex mutex;
    std::unordered_set<std::shared_ptr<Connection>> connections;

    void deliver(std::function<void()> action) {
        if (!*alive) return;
        options.post([guard = alive, stats = counts, start = Clock::now(), action = std::move(action)] {
            if (!*guard) return;
            stats->appWait.observe(start);
            action();
        });
    }
};

struct BodyReservation {
    explicit BodyReservation(std::shared_ptr<Counters> stats) : counts(std::move(stats)) {}
    ~BodyReservation() { counts->inFlight -= size; }
    std::shared_ptr<Counters> counts;
    std::size_t size = 0;
};

// The lock spans the actual enqueue as required by the caller's authorization
// gate. Every write, including the one being transferred, counts until completion.
class Channel final : public WebSocket {
public:
    Channel(std::shared_ptr<Counters> counts, std::size_t maxMessages, std::function<void()> wake);
    bool sendText(SharedBytes message) override;
    std::size_t queuedBytes() const override;
    void close(std::uint16_t code, std::string reason) override;
    void closeWithText(SharedBytes notice, std::size_t maxQueuedBytes) override;
    void abort() override;

    bool active() const;
    bool respond(HttpResponse response);
    bool accept(WebSocketCallbacks callbacks);
    void detach();
    void written();
    void resumeRead();
    // Serialize the start of a write with revocation, not its completion.
    // initiate must be nonblocking and must never reenter the channel.
    template<class Initiate>
    bool startWrite(Initiate initiate)
    {
        std::lock_guard lock(mutex_);
        if (!wake_ || pending_.aborted || !messages_ || messages_->empty() ||
            (pending_.closeBy && Clock::now() >= *pending_.closeBy))
            return false;
        // closeWithText may have replaced the front since take(). Select the
        // actual frame only while starting its write under this same lock.
        writing_ = true;
        initiate(messages_->front());
        return true;
    }

    struct Pending {
        bool aborted = false, closing = false, resume = false;
        std::uint16_t code = 1000;
        std::string reason;
        bool hasText = false;
        std::optional<Clock::time_point> closeBy;
        std::optional<HttpResponse> response;
        std::optional<WebSocketCallbacks> upgrade;
    };
    Pending take(bool canWrite);

private:
    void notify();
    void discardUnstarted();
    void enqueue(SharedBytes message);
    mutable std::mutex mutex_;
    std::shared_ptr<Counters> counts_;
    std::size_t maxMessages_, maxBytes_ = 0, bytes_ = 0;
    std::function<void()> wake_;
    bool scheduled_ = false, replied_ = false, writing_ = false;
    Pending pending_;
    // Ordinary HTTP requests never allocate a WebSocket deque.
    std::optional<std::deque<SharedBytes>> messages_;
};

struct RequestReply final : Reply {
    explicit RequestReply(std::shared_ptr<Channel> channel, std::shared_ptr<BodyReservation> budget)
        : channel(std::move(channel)), budget(std::move(budget)) {}
    ~RequestReply() override { if (active()) channel->abort(); }
    bool active() const override { return channel->active(); }
    // Only the caller that wins the single-use handoff drops this reference.
    // The session keeps its own reservation until the write or upgrade ends.
    bool send(HttpResponse response) override {
        if (!channel->respond(std::move(response))) return false;
        budget.reset();
        return true;
    }
    bool upgrade(WebSocketCallbacks callbacks) override {
        if (!channel->accept(std::move(callbacks))) return false;
        budget.reset();
        return true;
    }
    std::shared_ptr<Channel> channel;
    std::shared_ptr<BodyReservation> budget;
};

void startPlain(Service &, Tcp::socket socket);
void startTls(Service &, Tcp::socket socket, net::ssl::context &context);
} // namespace powercomm::network::detail
