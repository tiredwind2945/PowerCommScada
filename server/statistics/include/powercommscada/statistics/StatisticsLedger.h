#pragma once
#include "StatisticsConsumer.h"

namespace powercommscada::statistics {
struct SignalLedger {
    QString equipmentId, role;
    QVector<Interval> intervals;
    QVector<Edge> edges;
};
/// A bounded single-device query/rebuild ledger. The durable adapter must read
/// pages into this boundary, rather than expose its SQL handles to the domain.
class StatisticsLedger final {
public:
    static constexpr qsizetype MaximumIntervals = 100000;
    static constexpr qsizetype MaximumEdges = 100000;
    bool append(const SignalChange &, QString *error = nullptr);
    /// Apply a candidate whose raw evidence has already been verified by the
    /// caller. Digests provide CAS/idempotency, not evidence authentication.
    /// Known intervals outside the uncertain range are preserved.
    bool replaceUnknownRange(qint64 fromNanos, qint64 throughNanos, const QVector<Interval> &,
        const QVector<Edge> &, QByteArray expectedSha256, QByteArray installationSha256, QString *error = nullptr);
    bool replaceUnknownSuffix(qint64 fromNanos, const QVector<Interval> &, const QVector<Edge> &,
        QByteArray expectedSha256, QByteArray installationSha256, QString *error = nullptr);
    bool query(qint64 fromNanos, qint64 throughNanos, Totals *, QString *error = nullptr) const;
    QByteArray sha256() const;
    const SignalLedger &data() const { return m_data; }
private:
    SignalLedger m_data;
    QByteArray m_lastInstallation;
    QByteArray m_lastInstallationContent;
};
} // namespace powercommscada::statistics
