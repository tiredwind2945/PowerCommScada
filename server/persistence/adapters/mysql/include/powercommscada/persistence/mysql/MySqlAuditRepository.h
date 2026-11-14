#pragma once
#include "powercommscada/identity/audit/AuditEvent.h"
#include "powercommscada/identity/audit/AuditRetention.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
struct AuditPageRequest {
    QString projectId;
    quint64 afterSequence = 0;
    quint64 throughSequence = 0;
    int limit = 1000;
    bool retentionCandidates = false;
};
struct AuditPage {
    QVector<identity::audit::StoredAuditEvent> records;
    quint64 throughSequence = 0;
    bool hasMore = false;
};
/// An infrastructure port for authorized audit tasks; public HTTP authorization remains in IAM.
class MySqlAuditRepository final {
public:
    ~MySqlAuditRepository();
    static DbResult<std::unique_ptr<MySqlAuditRepository>> connect(const MySqlProbeConfig &config,QStringView password);
    static QByteArray targetDigest(const MySqlProbeConfig &config);
    DbResult<quint64> append(const identity::audit::AuditEvent &event);
    /// Idempotent delivery only: an existing ID must have the same verified payload.
    /// Retrying this method never repeats the business operation that emitted the event.
    DbResult<quint64> appendPrepared(const identity::audit::PreparedAuditEvent &record);
    DbResult<AuditPage> readPage(const AuditPageRequest &request);
    /// Local deployment maintenance; never reachable through the public audit API.
    DbResult<int> retireArchived(const identity::audit::AuditRetentionArchive &archive,
        const QByteArray &archiveSha256, QString actorId);
private:
    class Impl;
    explicit MySqlAuditRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
