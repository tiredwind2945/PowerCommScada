#pragma once

#include "powercommscada/identity/SessionService.h"
#include <QJsonObject>
#include <QMutex>
#include <QVector>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <memory>
#include <thread>

namespace powercommscada::app {

// Instance information requires the explicit action and a maintenance entry on
// one live project-wide binding. Device-only bindings cannot disclose the host.
bool canReadSystemInfo(const identity::CurrentSessionSuccess &, const QDateTime &);

// Internal, unprivileged Linux probe. Its only caller is the local sampler;
// requests cannot supply paths, PIDs or commands.
QJsonObject collectSystemProbe(const QJsonObject &configuration);
int systemInfoProbeMain();

class SystemInfoService final {
public:
    using Probe = std::function<QJsonObject()>;
    explicit SystemInfoService(QString dataDirectory, QString logDirectory, Probe probe = {}, bool localForward = false);
    ~SystemInfoService();
    void start();
    void stop();
    QJsonObject info() const;
    QJsonObject metrics(int minutes = 15) const;
    // Also used with deterministic counter snapshots by native tests.
    void accept(QJsonObject raw);
private:
    class ProbeProcess;
    std::unique_ptr<ProbeProcess> m_process;
    std::unique_ptr<ProbeProcess> m_capacityProcess;
    void run();
    QString m_dataDirectory, m_logDirectory, m_generation, m_startedAt;
    QString m_error;
    Probe m_probe;
    bool m_localForward = false;
    mutable QMutex m_mutex;
    QJsonObject m_info, m_previous, m_latest;
    QVector<QJsonObject> m_samples;
    std::chrono::steady_clock::time_point m_lastAccepted;
    std::mutex m_waitMutex;
    std::condition_variable m_wait;
    std::atomic_bool m_stopping{true};
    std::thread m_thread;
};
}
