#include "Internal.h"

namespace powercomm::network::detail {
Channel::Channel(std::shared_ptr<Counters> counts, std::size_t maxMessages, std::function<void()> wake)
    : counts_(std::move(counts)), maxMessages_(maxMessages), wake_(std::move(wake)) {}

void Channel::notify()
{
    if (wake_ && !scheduled_) {
        scheduled_ = true;
        wake_();
    }
}

bool Channel::active() const
{
    std::lock_guard lock(mutex_);
    return wake_ && !replied_ && !pending_.aborted;
}

bool Channel::respond(HttpResponse response)
{
    std::lock_guard lock(mutex_);
    if (!wake_ || replied_ || pending_.aborted) return false;
    replied_ = true;
    bytes_ = response.body.size();
    peak(counts_->queuedPeak, counts_->queued += bytes_);
    pending_.response.emplace(std::move(response));
    notify();
    return true;
}

bool Channel::accept(WebSocketCallbacks callbacks)
{
    std::lock_guard lock(mutex_);
    if (!wake_ || replied_ || pending_.aborted) return false;
    replied_ = webSocket_ = true;
    maxBytes_ = callbacks.maxQueuedBytes;
    pending_.upgrade.emplace(std::move(callbacks));
    notify();
    return true;
}

bool Channel::sendText(std::string message)
{
    std::lock_guard lock(mutex_);
    if (!wake_ || !webSocket_ || pending_.aborted || pending_.closing) return false;
    if (messages_.size() >= maxMessages_ || message.size() > maxBytes_ - bytes_) {
        ++counts_->rejected;
        return false;
    }
    bytes_ += message.size();
    peak(counts_->queuedPeak, counts_->queued += message.size());
    messages_.push_back(std::make_shared<std::string>(std::move(message)));
    notify();
    return true;
}

std::size_t Channel::queuedBytes() const
{
    std::lock_guard lock(mutex_);
    return bytes_;
}

void Channel::written()
{
    std::lock_guard lock(mutex_);
    if (messages_.empty()) return;
    bytes_ -= messages_.front()->size();
    counts_->queued -= messages_.front()->size();
    messages_.pop_front();
}

void Channel::close(std::uint16_t code, std::string reason)
{
    std::lock_guard lock(mutex_);
    if (!wake_ || pending_.closing || pending_.aborted) return;
    pending_.closing = true;
    pending_.code = code;
    pending_.reason = reason.size() <= 123 ? std::move(reason) : std::string{};
    notify();
}

void Channel::abort()
{
    std::lock_guard lock(mutex_);
    if (!wake_ || pending_.aborted) return;
    pending_.aborted = true;
    messages_.clear();
    counts_->queued -= bytes_;
    bytes_ = 0;
    notify();
}

void Channel::resumeRead()
{
    std::lock_guard lock(mutex_);
    pending_.resume = true;
    notify();
}

void Channel::detach()
{
    std::lock_guard lock(mutex_);
    wake_ = {};
    messages_.clear();
    counts_->queued -= bytes_;
    bytes_ = 0;
}

Channel::Pending Channel::take(bool canWrite)
{
    std::lock_guard lock(mutex_);
    scheduled_ = false;
    Pending next;
    next.aborted = pending_.aborted;
    if (next.aborted) return next;
    next.resume = std::exchange(pending_.resume, false);
    next.response.swap(pending_.response);
    next.upgrade.swap(pending_.upgrade);
    if (canWrite && !messages_.empty()) next.text = messages_.front();
    else if (canWrite && pending_.closing) {
        next.closing = true;
        next.code = pending_.code;
        next.reason = pending_.reason;
    }
    return next;
}
} // namespace powercomm::network::detail
