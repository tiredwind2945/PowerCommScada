#include <powercomm/forwardwire/RuntimeBundleBudget.h>
#include <mutex>

namespace PowerComm::ForwardWire {
struct RuntimeBundleBudgetState {
    explicit RuntimeBundleBudgetState(qsizetype bytes,qsizetype leases):maximumBytes(bytes),maximumLeases(leases){}
    mutable std::mutex mutex;
    const qsizetype maximumBytes,maximumLeases;
    qsizetype bytes=0,leases=0;
    quint64 rejected=0;
};
RuntimeBundleLease::RuntimeBundleLease(std::shared_ptr<RuntimeBundleBudgetState> state,qsizetype bytes)
    :m_state(std::move(state)),m_bytes(bytes){}
RuntimeBundleLease::~RuntimeBundleLease(){
    if(!m_charged)return;
    std::lock_guard<std::mutex> lock(m_state->mutex);
    m_state->bytes-=m_bytes;--m_state->leases;
}
RuntimeBundleBudget::RuntimeBundleBudget(qsizetype bytes,qsizetype leases){
    if(bytes>0&&bytes<=MaximumBytes&&leases>0&&leases<=128)m_state=std::make_shared<RuntimeBundleBudgetState>(bytes,leases);
}
bool RuntimeBundleBudget::valid() const noexcept{return bool(m_state);}
std::shared_ptr<const RuntimeBundleLease> RuntimeBundleBudget::tryAcquire(qsizetype bytes) const {
    if(!m_state)return {};
    auto lease=std::shared_ptr<RuntimeBundleLease>(new RuntimeBundleLease(m_state,bytes));
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if(bytes<=0||bytes>m_state->maximumBytes-m_state->bytes||m_state->leases>=m_state->maximumLeases){++m_state->rejected;return {};}
    m_state->bytes+=bytes;++m_state->leases;lease->m_charged=true;return lease;
}
bool RuntimeBundleBudget::owns(const std::shared_ptr<const RuntimeBundleLease> &lease) const noexcept {
    return m_state&&lease&&lease->m_charged&&m_state==lease->m_state;
}
RuntimeBundleBudgetSnapshot RuntimeBundleBudget::snapshot() const {
    if(!m_state)return {};
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return {m_state->bytes,m_state->leases,m_state->rejected};
}
}
