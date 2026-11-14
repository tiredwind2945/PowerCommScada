#pragma once
#include <QByteArray>
#include <QString>
namespace powercommscada::identity::audit {
struct AuditArchiveFilter {
    QString scope,projectId,category,level,action,moduleId,actorId,subjectId,stableId,outcome;
    QString requestId,taskId,commandId,reasonCode,sourceId,configRevision,fromUtc,untilUtc;
    QString order=QStringLiteral("asc");
    int limit=50;
};
// Offline selection only: caller must own the archive. This is not an IAM grant
// and must never be exposed by an HTTP adapter without independent authorization.
class AuditArchiveQuery final {
public:
    static constexpr qsizetype MaximumResponseBytes=2*1024*1024;
    static QByteArray read(QByteArrayView archive,QByteArray pin,const AuditArchiveFilter &,
        QString cursor={},QString *error=nullptr);
};
}
