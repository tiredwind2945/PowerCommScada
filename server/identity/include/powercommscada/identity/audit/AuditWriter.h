#pragma once
#include "powercommscada/identity/audit/AuditEvent.h"

namespace powercommscada::identity::audit {
/// Prepares bounded, canonical safe events. Persistence belongs to repositories.
class AuditWriter final {
public:
    static constexpr qsizetype MaximumDetailsBytes = 8192;
    static constexpr qsizetype MaximumRecordBytes = 16384;
    static bool prepare(AuditEvent event, PreparedAuditEvent *record, QString *error = nullptr,
        QString stableId = {});
    static QByteArray canonicalPayload(const QString &stableId, const AuditEvent &event,
        QString *error = nullptr);
    static bool verify(const PreparedAuditEvent &record, QString *error = nullptr);
    /// Strict canonical wire record used by the local delivery spool.
    static bool decodeCanonical(QByteArrayView bytes, QByteArray digest,
        PreparedAuditEvent *record, QString *error = nullptr);
    /// Projection must use the same safe metadata whitelist as audit details.
    static QByteArray safeProjectionDigest(const QJsonObject &projection, QString *error = nullptr);
};
} // namespace powercommscada::identity::audit
