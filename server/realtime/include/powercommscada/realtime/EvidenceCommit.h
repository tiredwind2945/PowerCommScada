#pragma once
#include <condition_variable>
#include <memory>
#include <mutex>

namespace powercommscada::realtime {
// Process-local admission barrier. It grants no authority and is never encoded.
// Workers must wait outside their queue/store locks. The receiving thread settles
// it after the candidate root is committed, or aborts every reserved consumer.
class EvidenceCommit final {
public:
    enum class State { Pending, Committed, Aborted };
    State state() const { std::lock_guard<std::mutex> lock(m_mutex); return m_state; }
    bool wait() const {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_changed.wait(lock,[this]{return m_state!=State::Pending;});
        return m_state==State::Committed;
    }
    void settle(bool committed) {
        { std::lock_guard<std::mutex> lock(m_mutex);
          if(m_state!=State::Pending)return;
          m_state=committed?State::Committed:State::Aborted; }
        m_changed.notify_all();
    }
private:
    mutable std::mutex m_mutex;
    mutable std::condition_variable m_changed;
    State m_state=State::Pending;
};
struct EvidenceAdmissionResult {
    EvidenceAdmissionResult(bool value=false,std::shared_ptr<EvidenceCommit> barrier={})
        : accepted(value),commit(std::move(barrier)) {}
    operator bool() const { return accepted; }
    bool accepted=false;
    std::shared_ptr<EvidenceCommit> commit;
};
}
