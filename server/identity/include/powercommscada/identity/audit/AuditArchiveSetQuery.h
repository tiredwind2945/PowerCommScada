#pragma once
#include "powercommscada/identity/audit/AuditArchiveQuery.h"
#include <functional>
namespace powercommscada::identity::audit {
// Offline host-owned inputs only. Loader must read a private basename relative
// to the pinned manifest's directory and respect the supplied byte allowance.
class AuditArchiveSetQuery final {
public:
    static constexpr qsizetype MaximumManifestBytes=16*1024;
    static constexpr qsizetype MaximumTotalBytes=64*1024*1024;
    static constexpr int MaximumArchives=32;
    using Loader=std::function<QByteArray(const QString &basename,qsizetype maximum)>;
    static QByteArray read(QByteArrayView manifest,QByteArray pin,const Loader &,
        const AuditArchiveFilter &,QString cursor={},QString *error=nullptr);
};
}
