#include "Internal.h"
#include <algorithm>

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
    messages_.emplace();
    replied_ = true;
    maxBytes_ = callbacks.maxQueuedBytes;
    pending_.upgrade.emplace(std::move(callbacks));
    notify();
    return true;
}

bool Channel::sendText(SharedBytes message)
{
    std::lock_guard lock(mutex_);
    if (!wake_ || !messages_ || pending_.aborted || pending_.closing) return false;
    if (messages_->size() >= maxMessages_ || message.size() > maxBytes_ - bytes_) {
        ++counts_->rejected;
        return false;
    }
    enqueue(std::move(message));
    // An in-progress write keeps its frame at the front. Its completion
    // drives the next write, so only an empty-to-nonempty transition wakes I/O.
    if (messages_->size() == 1) notify();
    return true;
}

void Channel::enqueue(SharedBytes message)
{
    const auto size = message.size();
    messages_->push_back(std::move(message));
    bytes_ += size;
    peak(counts_->queuedPeak, counts_->queued += size);
}

void Channel::discardUnstarted()
{
    if (!messages_) return;
    const std::size_t retained = writing_ ? 1 : 0;
    while (messages_->size() > retained) {
        bytes_ -= messages_->back().size();
        counts_->queued -= messages_->back().size();
        messages_->pop_back();
    }
}

std::size_t Channel::queuedBytes() const
{
    std::lock_guard lock(mutex_);
    return bytes_;
}

void Channel::written()
{
    std::lock_guard lock(mutex_);
    writing_ = false;
    if (!messages_ || messages_->empty()) return;
    bytes_ -= messages_->front().size();
    counts_->queued -= messages_->front().size();
    messages_->pop_front();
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

void Channel::closeWithText(SharedBytes notice, std::size_t maxQueuedBytes)
{
    std::lock_guard lock(mutex_);
    if (!wake_ || !messages_ || pending_.closing || pending_.aborted) return;
    pending_.closing = true;
    pending_.closeBy = Clock::now() + std::chrono::seconds(1);
    discardUnstarted();
    const auto limit = (std::min)(maxQueuedBytes, maxBytes_);
    if (messages_->size() >= maxMessages_ || bytes_ > limit || notice.size() > limit - bytes_) {
        ++counts_->rejected;
        pending_.aborted = true;
    } else {
        enqueue(std::move(notice));
    }
    // Even with a blocked write, the strand must arm the absolute deadline.
    notify();
}

void Channel::abort()
{
    std::lock_guard lock(mutex_);
    if (!wake_ || pending_.aborted) return;
    pending_.aborted = true;
    discardUnstarted();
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
    messages_.reset();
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
    next.closeBy = pending_.closeBy;
    next.resume = std::exchange(pending_.resume, false);
    next.response.swap(pending_.response);
    next.upgrade.swap(pending_.upgrade);
    if (canWrite && messages_ && !messages_->empty()) next.hasText = true;
    else if (canWrite && pending_.closing) {
        next.closing = true;
        next.code = pending_.code;
        next.reason = pending_.reason;
    }
    return next;
}
} // namespace powercomm::network::detail
