#pragma once
#include "StatisticsPlan.h"

namespace powercommscada::statistics {
struct EvidenceRecord {
    Input input;
    QString pointId;
    QString channelId;
    QString bindingId;
};
struct EvidenceBatch {
    QString projectId, revisionId, nodeId, streamId, epoch;
    QByteArray planSha256;
    QVector<EvidenceRecord> records;
    QString captureSessionId;
};
struct SignalChange {
    QString equipmentId, role;
    Checkpoint before, after;
    Step step;
};
struct ConsumerStep {
    QString nodeId, streamId;
    quint64 nextSequence = 1;
    QVector<SignalChange> changes;
    bool replayed = false;
};
struct ConsumerPosition {
    QString streamId, epoch;
    quint64 nextSequence = 1, lastMonotonicNanos = 0;
    qint64 lastUtcNanos = 0;
    bool started = false;
    quint64 lastBatchFrom = 0;
    QByteArray lastBatchSha256;
    QString captureSessionId;
};
/// A frozen plan plus authenticated, complete raw batches. This is independent
/// of alarm rule state, selected history policies, and display subscriptions.
class StatisticsConsumer final {
public:
    StatisticsConsumer(Plan, qint64 enabledFromNanos);
    bool apply(const EvidenceBatch &, ConsumerStep *, QString *error = nullptr);
    const Plan &plan() const { return m_plan; }
    QJsonObject checkpoint() const;
    bool restore(const QJsonObject &, QString *error = nullptr);
private:
    struct Signal { QString equipmentId, role, pointId, nodeId, channelId; SignalMachine machine{equipment::RuntimeStatisticsSignal{}, 0}; };
    Plan m_plan;
    qint64 m_enabledFrom = 0;
    QMap<QString, Signal> m_signals;
    QHash<QString, QStringList> m_byPoint, m_byChannel, m_byNode;
    QMap<QString, ConsumerPosition> m_positions;
};
QJsonObject evidenceBatchJson(const EvidenceBatch &);
bool decodeEvidenceBatch(QByteArrayView, EvidenceBatch *, QString *error = nullptr);
} // namespace powercommscada::statistics
