#pragma once

#include "../infrastructure/repositories/LocalForwardConfigStore.h"
#include <functional>

namespace PowerCommForwarder {

// Synchronous coordinator; the owner serializes calls on its application thread.
// Preparation must validate and build the complete candidate without starting it.
// A failed start must leave the runtime stopped; failed stop is treated as unknown.
class LocalForwardConfigActivation final {
public:
    using Snapshot = LocalForwardConfigStore::Snapshot;
    struct Runtime {
        std::function<bool(const Snapshot &, QString *)> prepare;
        std::function<bool(QString *)> stop;
        std::function<bool(const Snapshot &, QString *)> start;
    };
    enum class State { Stopped, Running, SavedNotRunning, RuntimeUnknown };
    struct Result {
        LocalForwardConfigStore::Status status = LocalForwardConfigStore::Status::Unavailable;
        Snapshot saved;
        State state = State::Stopped;
        QString error;
    };

    LocalForwardConfigActivation(LocalForwardConfigStore &store, Runtime runtime);
    Result apply(const QJsonObject &configuration, qint64 expectedGeneration);
    Result startSaved();
    State state() const { return m_state; }

private:
    LocalForwardConfigStore &m_store;
    Runtime m_runtime;
    State m_state = State::Stopped;
    bool m_busy = false;
};
}
