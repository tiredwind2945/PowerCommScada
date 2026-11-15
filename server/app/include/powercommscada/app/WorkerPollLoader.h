#pragma once

#include <functional>
#include <type_traits>
#include <utility>

namespace powercommscada::app {

// A poll always reads current authoritative data. Only its connection state is
// reused, and the owning worker must release that state before its thread exits.
template<typename Result>
class WorkerPollLoader final
{
public:
    WorkerPollLoader() = default;

    template<typename Load,
             std::enable_if_t<!std::is_same_v<std::decay_t<Load>, WorkerPollLoader>, int> = 0>
    WorkerPollLoader(Load &&load) : m_load(std::forward<Load>(load)) {}

    WorkerPollLoader(std::function<Result()> load, std::function<void()> reset)
        : m_load(std::move(load)), m_reset(std::move(reset)) {}

    explicit operator bool() const { return bool(m_load); }
    Result operator()() const { return m_load(); }
    void resetWorkerState() const { if (m_reset) m_reset(); }

private:
    std::function<Result()> m_load;
    std::function<void()> m_reset;
};

} // namespace powercommscada::app
