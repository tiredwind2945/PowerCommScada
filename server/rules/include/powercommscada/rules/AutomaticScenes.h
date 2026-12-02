#pragma once
#include "powercommscada/control/Control.h"
#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/realtime/PointDependencyIndex.h"
#include <QHash>
namespace powercommscada::rules {
// Pure live-edge detector. A first sample establishes a baseline and never fires.
class AutomaticScenes final {
public:
    static constexpr qsizetype MaximumBaselines = 1024;
    static std::optional<bool> condition(const control::ControlSceneTrigger &, const realtime::PointState &);
    bool edge(const control::ControlTargetSet &, const control::ControlScene &,
              const realtime::PointPartitionBatch &, const realtime::PointPartitionUpdate &);
    struct Edge { quint64 sequence=0, admission=0; QDateTime deadline; };
    std::optional<Edge> takeEdge(const control::ControlTargetSet &, const control::ControlScene &,
        const realtime::PointPartitionBatch &, const realtime::PointPartitionUpdate &,
        quint64 admission, bool newerQueued, const QDateTime &recoveryDeadline);
    static std::optional<realtime::PointDependencyIndex> dependencyIndex(const control::ControlTargetSet &);
    void reset(QStringView project, const QSet<QString> &scenes);
    void baseline(const control::ControlTargetSet &, const control::ControlScene &,
                  const realtime::PointPartitionBatch &, const realtime::PointPartitionUpdate &);
    void reset() { m_baselines.clear(); }
private:
    struct Baseline {
        QString revision, instance, stream, binding;
        quint64 epoch=0, generation=0, sequence=0;
        std::optional<bool> value;
        std::optional<Edge> pending;
    };
    QHash<QString, Baseline> m_baselines;
};
}
