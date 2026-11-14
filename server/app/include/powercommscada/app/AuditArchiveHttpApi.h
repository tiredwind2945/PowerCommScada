#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include <QThreadPool>
#include <atomic>
namespace powercommscada::app {
struct AuditArchiveLookup {
    identity::audit::ArchiveLookupStatus status=identity::audit::ArchiveLookupStatus::Unavailable;
    std::optional<identity::audit::ArchivedAuditEvidence> evidence;
};
using AuditArchiveReader=std::function<AuditArchiveLookup(const identity::IdentityAuditRecord &,const std::function<bool()> &cancelled)>;
AuditArchiveReader createAuditArchiveReader(AppConfig::AuditArchiveReadSettings,QByteArray expectedTarget);
class AuditArchiveHttpApi final {
public:
    AuditArchiveHttpApi(identity::BoundedAuthenticationWorker &,AuditArchiveReader);
    ~AuditArchiveHttpApi();
    QFuture<transport::HttpResponse> read(const transport::HttpRequest &);
    void stop();
    void resume(){m_stopping=false;}
    int inFlight() const{return m_inFlight.load();}
    quint64 rejectedCount()const{return m_rejected.load();}
private:
    identity::BoundedAuthenticationWorker &m_auth;
    AuditArchiveReader m_reader;
    QThreadPool m_pool;
    std::atomic<bool> m_stopping{false};
    std::atomic<int> m_inFlight{0};
    std::atomic<quint64> m_rejected{0};
};
}
