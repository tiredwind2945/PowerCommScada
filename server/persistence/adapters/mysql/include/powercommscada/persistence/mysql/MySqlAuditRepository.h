#pragma once
#include "powercommscada/identity/audit/AuditEvent.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
struct AuditPageRequest {
    QString projectId;
    quint64 afterSequence = 0;
    quint64 throughSequence = 0;
    int limit = 1000;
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
    DbResult<quint64> append(const identity::audit::AuditEvent &event);
    DbResult<AuditPage> readPage(const AuditPageRequest &request);
private:
    class Impl;
    explicit MySqlAuditRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
