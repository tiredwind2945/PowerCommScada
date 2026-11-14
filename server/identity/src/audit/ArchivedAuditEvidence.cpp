#include "powercommscada/identity/audit/ArchivedAuditEvidence.h"
#include "powercommscada/identity/audit/AuditRetention.h"
#include <QRegularExpression>
namespace powercommscada::identity::audit {
bool matchesArchivedReceipt(const StoredAuditEvent &receipt,const ArchivedAuditEvidence &e){
    static const QRegularExpression hex(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    quint64 sequence=0;
    if(!AuditWriter::verify(e.original.record)||e.original.legacyUnverified
        ||!AuditRetention::matchesReceipt(receipt,e.original.record,&sequence)||sequence!=e.original.sequence
        ||!hex.match(QString::fromLatin1(e.archiveSetSha256)).hasMatch()
        ||e.archiveSha256s.isEmpty()||e.archiveSha256s.size()>32
        ||!e.archiveSha256s.contains(receipt.record.event.details["archiveSha256"].toString()))return false;
    QString previous;for(const auto &pin:e.archiveSha256s){if(!hex.match(pin).hasMatch()||pin<=previous)return false;previous=pin;}
    return true;
}
}
