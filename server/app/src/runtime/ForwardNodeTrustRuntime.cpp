#include "powercommscada/app/ForwardNodeTrustRuntime.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QRecursiveMutex>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QThread>
#include <QPromise>
#include <algorithm>

namespace powercommscada::app {
namespace {
using Lease = identity::AuthorizationLeaseProof;
constexpr qint64 Lifetime = Lease::LifetimeMilliseconds;
bool identifier(const QString &s) {
    static const QRegularExpression pattern("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    return pattern.match(s).hasMatch();
}
QByteArray encode(identity::ForwardNodeCredential c) {
    static const QRegularExpression fingerprint("^[0-9a-f]{64}$");
    if (!identifier(c.nodeId) || !identifier(c.machineIdentityId)
        || !fingerprint.match(c.certificateSha256).hasMatch() || !c.rowVersion || !c.authzVersion
        || c.grants.size() > 1024) return {};
    std::sort(c.grants.begin(), c.grants.end(), [](const auto &a, const auto &b) { return a.projectId < b.projectId; });
    QJsonArray grants; QString last;
    for (const auto &g : c.grants) {
        if (!identifier(g.projectId) || !g.rowVersion || last == g.projectId) return {};
        last = g.projectId;
        grants.append(QJsonArray{g.projectId, g.enabled, QString::number(g.rowVersion)});
    }
    return QJsonDocument(QJsonArray{c.nodeId,c.machineIdentityId,c.certificateSha256,c.enabled,c.managed,
        QString::number(c.rowVersion),QString::number(c.authzVersion),grants}).toJson(QJsonDocument::Compact);
}
}
struct ForwardNodeTrustRuntime::State {
    QRecursiveMutex mutex;
    std::shared_ptr<const Lease> lease;
    Lease::Epoch leaseEpoch = 0;
    QHash<QString,QByteArray> evidence;
    QSet<QString> allowed;
    quint64 generation = 1, ticket = 1;
    qint64 until = 0;
    int mutations = 0;
    bool stopped = true, available = false;
    void close() { ++generation; available = false; until = 0; allowed.clear(); evidence.clear(); }
};
struct ForwardNodeTrustRuntime::Loaded {
    qint64 began = Lease::observationStarted();
    bool ok = false;
    QHash<QString,QByteArray> evidence;
    QSet<QString> allowed;
};
ForwardNodeTrustRuntime::ForwardNodeTrustRuntime(RepositoryFactory factory,
    QList<AppConfig::ForwardIngressSettings::Registration> registrations,
    std::shared_ptr<const Lease> lease, QObject *parent)
    : QObject(parent), m_factory(std::move(factory)), m_registrations(std::move(registrations)),
      m_state(std::make_shared<State>()) {
    m_state->lease = std::move(lease);
    m_pool.setMaxThreadCount(1); m_pool.setExpiryTimeout(-1);
    m_timer.setInterval(Lease::ProbeIntervalMilliseconds);
    connect(&m_timer,&QTimer::timeout,this,&ForwardNodeTrustRuntime::reload);
}
ForwardNodeTrustRuntime::~ForwardNodeTrustRuntime() { stop(); }
ForwardNodeTrustRuntime::Loaded ForwardNodeTrustRuntime::load() {
    Loaded result;
    const auto discardFailed=qScopeGuard([&]{if(!result.ok)m_workerRepository.reset();});
    try {
        if(!m_workerRepository)m_workerRepository=m_factory?m_factory():nullptr;
        auto *repo=m_workerRepository.get();
        if (!repo) return result;
        for (const auto &r : m_registrations) {
            auto found = repo->find(r.nodeId);
            if (!found) return result;
            if (!found.value()) { result.evidence.insert(r.nodeId, {}); continue; }
            const auto &c = *found.value();
            const auto bytes = encode(c);
            if (bytes.isEmpty() || c.nodeId != r.nodeId) return result;
            result.evidence.insert(r.nodeId, bytes);
            if (!c.enabled || !c.managed || c.machineIdentityId != r.machineIdentityId
                || c.certificateSha256.toLatin1() != r.certificateSha256) continue;
            QSet<QString> grants;
            for (const auto &g : c.grants) if (g.enabled) grants.insert(g.projectId);
            bool allowed = true;
            for (const auto &project : r.projectIds) allowed &= grants.contains(project);
            if (allowed) result.allowed.insert(r.nodeId);
        }
        result.ok = true;
    } catch (...) { result.ok = false; }
    return result;
}
bool ForwardNodeTrustRuntime::install(Loaded loaded, quint64 ticket) {
    QMutexLocker lock(&m_state->mutex);
    auto &s = *m_state;
    if (s.stopped || s.mutations || s.ticket != ticket) return false;
    const auto now = Lease::observationStarted();
    if (!loaded.ok || now - loaded.began >= Lifetime || !s.lease || !s.lease->usable(s.leaseEpoch)) {
        s.close(); return false;
    }
    if (!s.available || s.until <= now || s.evidence != loaded.evidence || s.allowed != loaded.allowed)
        ++s.generation;
    s.evidence = std::move(loaded.evidence); s.allowed = std::move(loaded.allowed);
    s.until = loaded.began + Lifetime; s.available = true;
    return true;
}
bool ForwardNodeTrustRuntime::start(QString *error) {
    if (QThread::currentThread() != thread()) return false;
    stop();
    QSet<QString> nodes, certificates;
    bool valid = m_factory && !m_registrations.isEmpty() && m_registrations.size() <= 16;
    for (const auto &r : m_registrations) {
        valid &= identifier(r.nodeId) && identifier(r.machineIdentityId) && !nodes.contains(r.nodeId)
            && !certificates.contains(QString::fromLatin1(r.certificateSha256)) && !r.projectIds.isEmpty()
            && r.projectIds.size() <= 1024;
        identity::ForwardNodeCredential c;
        c.nodeId=r.nodeId; c.machineIdentityId=r.machineIdentityId; c.certificateSha256=QString::fromLatin1(r.certificateSha256);
        c.rowVersion=c.authzVersion=1;
        for (const auto &p : r.projectIds) c.grants.append({p,true,1});
        valid &= !encode(c).isEmpty();
        nodes.insert(r.nodeId); certificates.insert(QString::fromLatin1(r.certificateSha256));
    }
    quint64 ticket;
    {
        QMutexLocker lock(&m_state->mutex);
        if (!valid || m_state->mutations || !m_state->lease || !m_state->lease->usable()) {
            if (error) *error=QStringLiteral("节点信任配置或运行租约不可用"); return false;
        }
        m_state->stopped=false; m_state->leaseEpoch=m_state->lease->stamp(); ticket=++m_state->ticket;
    }
    auto promise=std::make_shared<QPromise<Loaded>>();promise->start();auto future=promise->future();
    m_workerStarted=true;m_pool.start([this,promise]{promise->addResult(load());promise->finish();});
    future.waitForFinished();
    if (!install(future.result(),ticket)) {
        if (error) *error=QStringLiteral("节点信任读取失败或证明已过期"); stop(); return false;
    }
    m_timer.start(); return true;
}
void ForwardNodeTrustRuntime::stop() {
    m_timer.stop();
    { QMutexLocker lock(&m_state->mutex); m_state->stopped=true; ++m_state->ticket; m_state->close(); }
    if(m_workerStarted)m_pool.start([this]{m_workerRepository.reset();});
    m_pool.waitForDone();
    m_workerStarted=false;
    // A queued completion from a previous start may run later. Its ticket is
    // rejected and it must not clear the new generation's in-flight flag.
    m_inFlightTicket=0;
}
void ForwardNodeTrustRuntime::reload() {
    quint64 ticket;
    {
        QMutexLocker lock(&m_state->mutex);
        if (m_state->stopped || m_state->mutations || m_inFlightTicket) return;
        if (!m_state->lease || !m_state->lease->usable(m_state->leaseEpoch)) {
            m_state->stopped=true; ++m_state->ticket; m_state->close(); m_timer.stop(); return;
        }
        ticket=++m_state->ticket; m_inFlightTicket=ticket;
    }
    m_pool.start([this,ticket] {
        auto loaded=load();
        QMetaObject::invokeMethod(this,[this,ticket,loaded=std::move(loaded)]() mutable {
            { QMutexLocker lock(&m_state->mutex);
              if (m_inFlightTicket == ticket) m_inFlightTicket=0;
              if (m_state->ticket != ticket) return; }
            const bool ok=install(std::move(loaded),ticket); emit refreshed(ok);
        },Qt::QueuedConnection);
    });
}
transport::OutboundGuard ForwardNodeTrustRuntime::guard(QStringView nodeId) const {
    QMutexLocker lock(&m_state->mutex);
    const auto state=m_state; const auto generation=state->generation; const auto node=nodeId.toString();
    return [state,generation,node](const std::function<void()> &action) {
        QMutexLocker lock(&state->mutex);
        if (!action || state->stopped || state->mutations || !state->available
            || state->generation != generation || state->until <= Lease::observationStarted()
            || !state->lease || !state->lease->usable(state->leaseEpoch) || !state->allowed.contains(node)) return false;
        action(); return true;
    };
}
std::shared_ptr<void> ForwardNodeTrustRuntime::authorizationMutation() {
    const auto state=m_state;
    { QMutexLocker lock(&state->mutex);
      if (state->stopped || !state->lease || !state->lease->usable(state->leaseEpoch)) return {};
      ++state->mutations; ++state->ticket; state->close(); }
    return std::shared_ptr<void>(new int(0),[state](void *p) {
        delete static_cast<int *>(p);
        QMutexLocker lock(&state->mutex); --state->mutations;
    });
}

std::shared_ptr<ForwardNodeTrustRuntime> createMySqlForwardNodeTrustRuntime(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets,
    QList<AppConfig::ForwardIngressSettings::Registration> registrations,
    std::shared_ptr<const Lease> lease) {
    if (!settings.enabled || !secrets) return {};
    return std::make_shared<ForwardNodeTrustRuntime>([settings,secrets]() -> std::unique_ptr<identity::IForwardNodeTrustRepository> {
        QString password;
        const auto wipe=qScopeGuard([&]{session_http::wipe(password);});
        if (!settings.mysql.allowEmptyPassword) {
            const auto secret=secrets->resolve(settings.mysql.passwordSecretRef);
            if (!secret.succeeded() || !secret.value) return {};
            password=QString::fromUtf8(secret.value->bytes());
        }
        persistence::mysql::MySqlProbeConfig c;
        c.host=settings.mysql.host; c.port=settings.mysql.port; c.databaseName=settings.mysql.databaseName;
        c.username=settings.mysql.username; c.connectOptions=settings.mysql.connectOptions;
        auto repo=persistence::mysql::MySqlForwardNodeTrustRepository::connect(c,password);
        return repo ? repo.takeValue() : nullptr;
    },std::move(registrations),std::move(lease));
}
}
