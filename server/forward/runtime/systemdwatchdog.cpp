#include "systemdwatchdog.h"
#include <QPointer>
#include <algorithm>
#include <limits>
#ifdef Q_OS_LINUX
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstddef>
#include <cstring>
#endif

namespace PowerCommForwarder {
SystemdWatchdog::SystemdWatchdog(Probe probe, QObject *parent)
    : QObject(parent), m_probe(std::move(probe)) {
    connect(&m_timer, &QTimer::timeout, this, [this] {
        if (m_pending) return;
        m_pending = true;
        const QPointer<SystemdWatchdog> self(this);
        m_probe([self] {
            if (!self || !self->m_started) return;
            self->m_pending = false;
            self->notify("WATCHDOG=1");
        });
    });
}
SystemdWatchdog::~SystemdWatchdog() { stopping(); }
bool SystemdWatchdog::notify(const QByteArray &message) {
#ifdef Q_OS_LINUX
    sockaddr_un address{}; address.sun_family = AF_UNIX;
    if (m_socket.size() < 2 || m_socket.size() >= qsizetype(sizeof(address.sun_path))) return false;
    if (m_socket.front() != '/' && m_socket.front() != '@') return false;
    memcpy(address.sun_path, m_socket.constData(), size_t(m_socket.size()));
    const bool abstract = m_socket.front() == '@';
    if (abstract) address.sun_path[0] = '\0';
    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    const auto size = socklen_t(offsetof(sockaddr_un, sun_path) + m_socket.size() + (abstract ? 0 : 1));
    const auto sent = ::sendto(fd, message.constData(), size_t(message.size()), MSG_NOSIGNAL,
                              reinterpret_cast<const sockaddr *>(&address), size);
    ::close(fd);
    return sent == message.size();
#else
    Q_UNUSED(message)
    return false;
#endif
}
void SystemdWatchdog::start() {
    m_socket = qgetenv("NOTIFY_SOCKET");
    if (m_socket.isEmpty() || m_started) return;
    m_started = notify("READY=1\nSTATUS=Forwarder ready");
    bool valid = false;
    const auto usec = qEnvironmentVariable("WATCHDOG_USEC").toULongLong(&valid);
#ifdef Q_OS_LINUX
    const auto pid = qgetenv("WATCHDOG_PID");
    if (!pid.isEmpty() && pid.toLongLong() != ::getpid()) return;
#endif
    if (!m_started || !valid || usec < 30000) return;
    m_timer.start(int(std::clamp<quint64>(usec / 3000, 10, std::numeric_limits<int>::max())));
}
void SystemdWatchdog::stopping() {
    m_timer.stop();
    if (m_started) notify("STOPPING=1");
    m_started = false;
}
}
