#pragma once
#include "powercommscada/identity/audit/AuditWriter.h"
#include <QMap>
#include <QVector>
namespace powercommscada::identity::audit {
struct AuditRetentionPolicy {
    bool cleanupEnabled = false;
    QMap<QString, int> categoryDays;
    int batchLimit = 200;
    qint64 minimumArchiveFreeBytes = 1024LL * 1024 * 1024;
};
struct AuditRetentionArchive {
    QString archiveId;
    QByteArray targetSha256;
    QDateTime capturedAtUtc;
    AuditRetentionPolicy policy;
    quint64 afterSequence = 0, scannedThrough = 0;
    bool hasMore = false;
    QVector<StoredAuditEvent> records;
};
class AuditRetention final {
public:
    static constexpr qsizetype MaximumArchiveBytes = 16 * 1024 * 1024;
    static bool decodePolicy(const QJsonObject &, AuditRetentionPolicy *);
    static QJsonObject encodePolicy(const AuditRetentionPolicy &);
    static QByteArray policyDigest(const AuditRetentionPolicy &);
    static bool eligible(const StoredAuditEvent &, const AuditRetentionPolicy &, const QDateTime &);
    static QByteArray encode(const AuditRetentionArchive &);
    static bool decode(QByteArrayView, AuditRetentionArchive *);
    static QString receiptId(QStringView originalId);
    static PreparedAuditEvent receipt(const StoredAuditEvent &, const QByteArray &archiveSha256,
        const AuditRetentionPolicy &, QString actorId, QDateTime nowUtc);
    static bool matchesReceipt(const StoredAuditEvent &receipt, const PreparedAuditEvent &original,
        quint64 *originalSequence = nullptr);
};
}
