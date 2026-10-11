#pragma once
#include <QObject>
#include <QTimer>
#include <functional>

namespace PowerCommForwarder {
// The probe must return through every event loop whose liveness is required.
class SystemdWatchdog final : public QObject {
public:
    using Probe = std::function<void(std::function<void()>)>;
    explicit SystemdWatchdog(Probe probe, QObject *parent = nullptr);
    ~SystemdWatchdog() override;
    void start();
    void stopping();
private:
    bool notify(const QByteArray &message);
    Probe m_probe;
    QTimer m_timer;
    QByteArray m_socket;
    bool m_pending = false;
    bool m_started = false;
};
}
