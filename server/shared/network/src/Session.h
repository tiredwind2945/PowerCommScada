#pragma once

#include "Internal.h"
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <algorithm>

namespace powercomm::network::detail {
namespace beast = boost::beast;
namespace http = beast::http;
namespace ws = beast::websocket;

// The TCP socket's executor is a per-connection strand. HTTP and WebSocket
// share the same stream, including TLS state, throughout an upgrade.
template<class Stream>
class Session final : public Connection, public std::enable_shared_from_this<Session<Stream>> {
    using Self = Session<Stream>;
    using Parser = http::request_parser<http::buffer_body>;
    using ResponseBody = http::span_body<const char>;
    using Response = http::response<ResponseBody>;
    using std::enable_shared_from_this<Self>::shared_from_this;

    Service &service_;
    const NetworkLimits &limits_;
    Counters &counts_;
    ws::stream<Stream, false> socket_;
    struct Deadline {
        explicit Deadline(const typename Stream::executor_type &io) : timer(io) {}
        net::steady_timer timer;
        std::optional<Clock::time_point> due;
        bool waiting = false;
    };
    Deadline timer_, writeTimer_;
    beast::flat_buffer buffer_;
    std::optional<Parser> parser_;
    SharedBytes responseBytes_; // outlives the span, including on cancellation
    std::optional<Response> response_;
    std::optional<http::response_serializer<ResponseBody>> serializer_;
    HttpRequest request_;
    std::shared_ptr<BodyReservation> budget_;
    std::shared_ptr<Channel> channel_;
    WebSocketCallbacks callbacks_;
    Clock::time_point started_;
    std::string peer_;
    std::array<char, 16384> chunk_;
    std::size_t maxBody_ = 0;
    bool keepAlive_ = false, head_ = false, ended_ = false;
    bool reservedWs_ = false, upgraded_ = false, writing_ = false, closing_ = false;
    bool terminalDeadline_ = false;

    auto &stream() { return socket_.next_layer(); }
    auto executor() { return socket_.get_executor(); }

    // Confined to the connection strand. Progress normally pushes the deadline
    // out, so let the existing wait check the new time instead of cancelling
    // and posting another handler for every chunk, frame or keep-alive request.
    void arm(Deadline &slot, Clock::time_point due)
    {
        slot.due = due;
        if (slot.waiting && slot.timer.expiry() <= due) return;
        slot.waiting = true;
        slot.timer.expires_at(due);
        slot.timer.async_wait([self = shared_from_this(), &slot, due](Error ec) {
            // A shorter deadline may have replaced an already queued wait.
            if (ec || self->ended_ || slot.timer.expiry() != due) return;
            slot.waiting = false;
            if (!slot.due) return;
            if (Clock::now() < *slot.due) return self->arm(slot, *slot.due);
            if (!self->upgraded_ || &slot == &self->writeTimer_ || self->closing_ || self->terminalDeadline_)
                ++self->counts_.timeouts; // normal subscription expiry is not a timeout
            self->finish();
        });
    }

    void deadline(std::chrono::seconds duration) { arm(timer_, Clock::now() + duration); }

    void finish()
    {
        if (ended_) return;
        ended_ = true;
        if (channel_) channel_->detach();
        Error ignored;
        timer_.timer.cancel();
        writeTimer_.timer.cancel();
        auto &tcp = beast::get_lowest_layer(socket_);
        tcp.shutdown(Tcp::socket::shutdown_both, ignored);
        tcp.close(ignored);
        if (reservedWs_) --counts_.ws;
        else --counts_.http;
        ++counts_.disconnected;
        if (upgraded_ && callbacks_.disconnected)
            service_.deliver(std::move(callbacks_.disconnected));
        std::lock_guard lock(service_.mutex);
        service_.connections.erase(shared_from_this());
    }

    void begin()
    {
        Error ec;
        auto &tcp = beast::get_lowest_layer(socket_);
        auto remote = tcp.remote_endpoint(ec);
        if (ec) return finish();
        peer_ = remote.address().to_string();
        tcp.set_option(Tcp::no_delay(true), ec);
        if constexpr (std::is_same_v<Stream, Tcp::socket>) {
            readHeader();
        } else {
            deadline(limits_.handshake);
            stream().async_handshake(net::ssl::stream_base::server, [self = shared_from_this()](Error ec) {
                if (ec || self->ended_) return self->finish();
                self->readHeader();
            });
        }
    }

    void readHeader()
    {
        if (ended_ || !*service_.alive) return finish();
        serializer_.reset();
        response_.reset();
        responseBytes_ = SharedBytes{};
        request_ = {};
        budget_.reset();
        keepAlive_ = head_ = false;
        started_ = Clock::now();
        deadline(limits_.idle);
        parser_.emplace();
        parser_->header_limit(static_cast<std::uint32_t>(limits_.headerBytes));
        parser_->body_limit(limits_.bodyBytes);
        http::async_read_header(stream(), buffer_, *parser_,
            [self = shared_from_this()](Error ec, std::size_t transferred) {
                if (self->ended_) return;
                self->counts_.rx += transferred;
                if (ec) return self->parseError(ec);
                self->headerReady();
            });
    }

    void parseError(Error ec)
    {
        if (ec == http::error::header_limit || ec == http::error::buffer_overflow)
            return reject(413, "HEADERS_TOO_LARGE");
        if (ec == http::error::body_limit) return reject(413, "PAYLOAD_TOO_LARGE");
        if (ec == http::error::end_of_stream || ec == net::error::eof ||
            ec.category() != make_error_code(http::error::bad_method).category())
            return finish();
        reject(400, "INVALID_REQUEST");
    }

    void headerReady()
    {
        // Exclude the previous response's keep-alive idle period.
        started_ = Clock::now();
        const auto &message = parser_->get();
        auto &req = request_;
        req.target = std::string(message.target());
        req.method = std::string(message.method_string());
        req.peerAddress = peer_;
        head_ = message.method() == http::verb::head;
        if (req.target.empty() || req.target.front() != '/' || req.target.rfind("//", 0) == 0 ||
            req.target.find('#') != std::string::npos ||
            (limits_.strictHttp && (message.version() != 11 || message.count(http::field::transfer_encoding))))
            return reject(400, "INVALID_REQUEST");

        // Beast indexes field names case-insensitively. Only the strict
        // management endpoint needs a duplicate check for arbitrary names.
        if (!limits_.strictHttp && (message.count(http::field::host) > 1 ||
            message.count(http::field::content_length) > 1 ||
            message.count(http::field::transfer_encoding) > 1 ||
            message.count(http::field::expect) > 1))
            return reject(400, "INVALID_REQUEST");
        std::unordered_set<std::string> seen;
        for (const auto &field : message) {
            std::string key(field.name_string());
            for (char &c : key) if ('A' <= c && c <= 'Z') c += 'a' - 'A';
            if (limits_.strictHttp && !seen.insert(key).second)
                return reject(400, "INVALID_REQUEST");
            req.headers.emplace_back(std::move(key), field.value());
        }
        req.upgrade = ws::is_upgrade(message);
        keepAlive_ = !limits_.strictHttp && message.keep_alive();
        maxBody_ = limits_.bodyBytes;
        if (service_.options.bodyLimit)
            maxBody_ = std::min(maxBody_, service_.options.bodyLimit(req.method, req.target));
        const auto length = parser_->content_length().value_or(0);
        if (length > maxBody_) return reject(413, "PAYLOAD_TOO_LARGE");
        if (req.upgrade && (length || message.chunked())) return reject(400, "INVALID_REQUEST");
        if (!reserveBody(length)) return overloaded();
        const auto expect = message[http::field::expect];
        if (!expect.empty() && !limits_.strictHttp) {
            if (!beast::iequals(expect, "100-continue")) return reject(417, "INVALID_REQUEST");
            if (!parser_->is_done()) {
                response_.emplace(http::status::continue_, 11);
                http::async_write(stream(), *response_, [self = shared_from_this()](Error ec, std::size_t n) {
                    if (ec || self->ended_) return self->finish();
                    self->counts_.tx += n;
                    self->response_.reset();
                    self->readBody();
                });
                return;
            }
        }
        readBody();
    }

    bool reserveBody(std::size_t bytes)
    {
        if (!bytes) return true;
        if (!budget_) budget_ = std::make_shared<BodyReservation>(service_.counts);
        if (!reserve(counts_.inFlight, bytes, limits_.inFlightBytes)) return false;
        budget_->size += bytes;
        return true;
    }

    void overloaded() { reject(limits_.strictHttp ? 429 : 503, "QUEUE_FULL"); }

    void readBody()
    {
        if (parser_->is_done()) return dispatch();
        if (!limits_.strictHttp) deadline(limits_.idle);
        auto &body = parser_->get().body();
        body.data = chunk_.data();
        body.size = chunk_.size();
        http::async_read_some(stream(), buffer_, *parser_,
            [self = shared_from_this()](Error ec, std::size_t n) {
                if (self->ended_) return;
                self->counts_.rx += n;
                if (ec && ec != http::error::need_buffer) return self->parseError(ec);
                const auto used = self->chunk_.size() - self->parser_->get().body().size;
                auto &bytes = self->request_.body;
                if (used > self->maxBody_ - bytes.size())
                    return self->reject(413, "PAYLOAD_TOO_LARGE");
                if (self->parser_->chunked() && !self->reserveBody(used)) return self->overloaded();
                if (used && bytes.empty() && !self->parser_->chunked())
                    bytes.reserve(self->budget_->size);
                bytes.append(self->chunk_.data(), used);
                self->readBody();
            });
    }

    std::shared_ptr<Reply> reply()
    {
        // Only post while Channel is attached, which is synchronized with
        // detach() before removal from the I/O registry.
        channel_ = std::make_shared<Channel>(service_.counts, limits_.maxQueuedMessages, [this, io = executor()] {
            net::post(io, [self = shared_from_this(), start = Clock::now()] {
                if (self->ended_) return;
                self->counts_.ioWait.observe(start);
                self->pump();
            });
        });
        return std::make_shared<RequestReply>(channel_, budget_);
    }

    void dispatch()
    {
        ++counts_.requests;
        if (request_.upgrade) deadline(limits_.handshake);
        else if (!limits_.strictHttp) timer_.due.reset(); // worker deadlines govern business execution
        service_.deliver([handler = service_.options.request, req = std::move(request_), handle = reply()]() mutable {
            if (!handle->active()) return;
            try { handler(std::move(req), handle); }
            catch (...) { handle->send({500, "application/json", "{}", {}}); }
        });
    }

    void reject(int status, std::string code)
    {
        ++counts_.rejected;
        keepAlive_ = false;
        if (channel_) channel_->detach();
        deadline(limits_.idle);
        service_.deliver([error = service_.options.error, status, code = std::move(code), handle = reply()] {
            if (!handle->active()) return;
            if (error) handle->send(error(status, code));
            else handle->send({status, "application/json", "{}", {}});
        });
    }

    void writeResponse(HttpResponse value)
    {
        auto &message = response_.emplace();
        message.version(parser_->is_header_done() ? parser_->get().version() : 11);
        message.result(value.status);
        if (!value.contentType.empty()) message.set(http::field::content_type, value.contentType);
        for (const auto &[key, field] : value.headers) {
            if (beast::iequals(key, "content-length") || beast::iequals(key, "transfer-encoding") ||
                beast::iequals(key, "connection")) continue;
            message.insert(key, field);
        }
        message.keep_alive(keepAlive_);
        if (value.status >= 200 && value.status != 204 && value.status != 304) {
            message.content_length(value.body.size());
            if (!head_) {
                responseBytes_ = std::move(value.body);
                message.body() = {responseBytes_.data(), responseBytes_.size()};
            }
        }
        serializer_.emplace(message);
        writePart();
    }

    void writePart()
    {
        // Reset the idle deadline on progress, including for large exports.
        deadline(limits_.idle);
        http::async_write_some(stream(), *serializer_, [self = shared_from_this()](Error ec, std::size_t n) {
            self->counts_.tx += n;
            if (ec || self->ended_) return self->finish();
            if (!self->serializer_->is_done()) return self->writePart();
            self->counts_.record(self->started_);
            self->channel_->detach();
            self->channel_.reset();
            if (self->keepAlive_) return self->readHeader();
            if constexpr (!std::is_same_v<Stream, Tcp::socket>) {
                self->deadline(self->limits_.handshake);
                self->stream().async_shutdown([self](Error) { self->finish(); });
            } else self->finish();
        });
    }

    void upgrade(WebSocketCallbacks callbacks)
    {
        if (!ws::is_upgrade(parser_->get()) || buffer_.size() || !callbacks.opened)
            return reject(400, "INVALID_REQUEST");
        if (!reserve(counts_.ws, 1, limits_.maxWebSockets)) {
            if (limits_.strictHttp) return reject(401, "INVALID_TICKET");
            return reject(403, "UPGRADE_REJECTED");
        }
        --counts_.http;
        reservedWs_ = true;
        peak(counts_.wsPeak, counts_.ws);
        callbacks_ = std::move(callbacks);
        deadline(limits_.handshake);
        socket_.read_message_max(1024);
        socket_.async_accept(parser_->get(), [self = shared_from_this()](Error ec) {
            if (ec || self->ended_) return self->finish();
            self->timer_.due.reset();
            self->upgraded_ = true;
            self->counts_.record(self->started_);
            self->parser_.reset();
            self->budget_.reset();
            if (self->callbacks_.lifetime.count())
                self->deadline(self->callbacks_.lifetime);
            self->service_.deliver([opened = std::move(self->callbacks_.opened), channel = self->channel_] {
                opened(channel);
            });
            self->readMessage();
        });
    }

    void readMessage()
    {
        socket_.async_read(buffer_, [self = shared_from_this()](Error ec, std::size_t n) {
            if (ec || self->ended_) return self->finish();
            self->counts_.rx += n;
            if (!self->socket_.got_text() || !self->callbacks_.text)
                return self->channel_->close(1008, "Read-only stream");
            auto message = beast::buffers_to_string(self->buffer_.data());
            self->buffer_.consume(n);
            // Only one message per peer can wait for application dispatch.
            self->service_.deliver([text = self->callbacks_.text, channel = self->channel_,
                                    message = std::move(message)]() mutable {
                text(std::move(message));
                channel->resumeRead();
            });
        });
    }

    void pump()
    {
        if (ended_ || !channel_) return;
        auto next = channel_->take(!writing_ && !closing_);
        if (next.aborted) return finish();
        if (next.response) return writeResponse(std::move(*next.response));
        if (next.upgrade) return upgrade(std::move(*next.upgrade));
        if (!upgraded_ || closing_) return;
        if (next.closeBy && (!timer_.due || *next.closeBy < *timer_.due)) {
            terminalDeadline_ = true;
            arm(timer_, *next.closeBy);
        }
        if (timer_.due && Clock::now() >= *timer_.due) return finish();
        if (next.closing) {
            closing_ = true;
            // A close handshake cannot extend an absolute subscription lifetime.
            const auto closeBy = Clock::now() + limits_.handshake;
            if (!timer_.due || closeBy < *timer_.due) arm(timer_, closeBy);
            ws::close_reason reason;
            reason.code = next.code;
            reason.reason = next.reason;
            socket_.async_close(reason, [self = shared_from_this()](Error) { self->finish(); });
            return;
        }
        if (next.resume) readMessage();
        if (next.hasText) {
            const bool started = channel_->startWrite([&](const SharedBytes &frame) {
                writing_ = true;
                arm(writeTimer_, Clock::now() + limits_.idle);
                socket_.text(true);
                socket_.async_write(net::buffer(frame.data(), frame.size()),
                    [self = shared_from_this(), hold = frame](Error ec, std::size_t n) {
                        self->counts_.tx += n;
                        if (ec || self->ended_) return self->finish();
                        self->writeTimer_.due.reset();
                        self->channel_->written();
                        self->writing_ = false;
                        self->pump();
                    });
            });
            if (!started) finish();
        }
    }

public:
    template<class... Args>
    Session(Service &service, Args&&... args)
        : service_(service), limits_(service.options.limits), counts_(*service.counts),
          socket_(std::forward<Args>(args)...), timer_(executor()), writeTimer_(executor()),
          buffer_(limits_.headerBytes + 16384) {}

    void start()
    {
        auto self = shared_from_this();
        std::lock_guard lock(service_.mutex);
        service_.connections.insert(self);
        net::post(executor(), [self] { self->begin(); });
    }

    void cancel() override
    {
        net::post(executor(), [self = shared_from_this()] { self->finish(); });
    }
};
} // namespace powercomm::network::detail
