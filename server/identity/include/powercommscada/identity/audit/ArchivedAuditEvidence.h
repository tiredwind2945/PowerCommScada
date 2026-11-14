#pragma once
#include "powercommscada/identity/audit/AuditEvent.h"
#include <QStringList>
namespace powercommscada::identity::audit {
struct ArchivedAuditEvidence {
    StoredAuditEvent original;
    QByteArray archiveSetSha256;
    QStringList archiveSha256s;
};
enum class ArchiveLookupStatus { Success, Missing, Unavailable };
bool matchesArchivedReceipt(const StoredAuditEvent &receipt,const ArchivedAuditEvidence &);
}
