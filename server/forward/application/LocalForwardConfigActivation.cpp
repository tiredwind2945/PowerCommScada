#include "LocalForwardConfigActivation.h"

#include <QScopedValueRollback>
#include <limits>
#include <utility>

namespace PowerCommForwarder {
LocalForwardConfigActivation::LocalForwardConfigActivation(LocalForwardConfigStore &store, Runtime runtime)
    : m_store(store), m_runtime(std::move(runtime)) {}

LocalForwardConfigActivation::Result LocalForwardConfigActivation::apply(const QJsonObject &configuration, qint64 expectedGeneration) {
    using Status = LocalForwardConfigStore::Status;
    if (m_busy) return {Status::Unavailable, {}, m_state, "configuration operation in progress"};
    QScopedValueRollback<bool> busy(m_busy, true);
    if (!m_runtime.prepare || !m_runtime.stop || !m_runtime.start)
        return {Status::Unavailable, {}, m_state, "runtime unavailable"};
    const auto candidate = LocalForwardConfigStore::validate(configuration);
    if (!candidate.ok()) return {candidate.status, {}, m_state, candidate.error};
    const auto previous = m_store.read();
    if (!previous.ok()) return {previous.status, {}, m_state, previous.error};
    if (expectedGeneration != previous.snapshot.generation)
        return {Status::Conflict, previous.snapshot, m_state, "configuration generation changed"};
    if (candidate.snapshot.sha256 == previous.snapshot.sha256)
        return {Status::Ok, previous.snapshot, m_state, {}};
    if (expectedGeneration == std::numeric_limits<qint64>::max())
        return {Status::Unavailable, previous.snapshot, m_state, "configuration generation exhausted"};
    Snapshot next = candidate.snapshot; next.generation = expectedGeneration + 1;
    QString error;
    if (!m_runtime.prepare(next, &error)) return {Status::Invalid, previous.snapshot, m_state, error};
    if (m_state == State::RuntimeUnknown)
        return {Status::Unavailable, previous.snapshot, m_state, "runtime state unknown"};
    if (m_state == State::Running && !m_runtime.stop(&error)) {
        m_state = State::RuntimeUnknown;
        return {Status::Unavailable, previous.snapshot, m_state, error};
    }
    const bool wasRunning = m_state == State::Running;
    m_state = State::Stopped;
    const auto saved = m_store.replace(next.configuration, expectedGeneration);
    if (!saved.ok()) {
        // Only restore the previous runtime after re-reading its committed
        // configuration. Another writer or an uncertain commit must not cause
        // us to start a stale model while claiming it is current.
        const auto observed = m_store.read();
        if (!observed.ok()) {
            m_state = State::RuntimeUnknown;
            return {saved.status, {}, m_state, saved.error};
        }
        if (observed.snapshot.generation != previous.snapshot.generation
            || observed.snapshot.sha256 != previous.snapshot.sha256)
            return {saved.status, observed.snapshot, State::Stopped, saved.error};
        if (wasRunning) {
            QString restoreError;
            if (m_runtime.start(previous.snapshot, &restoreError)) m_state = State::Running;
            else { m_state = State::RuntimeUnknown; error = restoreError; }
        }
        return {saved.status, previous.snapshot, m_state, error.isEmpty() ? saved.error : saved.error + "; " + error};
    }
    if (m_runtime.start(saved.snapshot, &error)) m_state = State::Running;
    else m_state = State::SavedNotRunning;
    return {Status::Ok, saved.snapshot, m_state, error};
}

LocalForwardConfigActivation::Result LocalForwardConfigActivation::startSaved() {
    using Status = LocalForwardConfigStore::Status;
    if (m_busy || !m_runtime.prepare || !m_runtime.start || m_state == State::RuntimeUnknown)
        return {Status::Unavailable, {}, m_state, "runtime unavailable"};
    QScopedValueRollback<bool> busy(m_busy, true);
    const auto saved = m_store.read();
    if (!saved.ok()) return {saved.status, {}, m_state, saved.error};
    if (m_state == State::Running) return {Status::Ok, saved.snapshot, m_state, {}};
    QString error;
    if (!m_runtime.prepare(saved.snapshot, &error) || !m_runtime.start(saved.snapshot, &error)) {
        m_state = State::SavedNotRunning;
        return {Status::Ok, saved.snapshot, m_state, error};
    }
    m_state = State::Running;
    return {Status::Ok, saved.snapshot, m_state, {}};
}
}
