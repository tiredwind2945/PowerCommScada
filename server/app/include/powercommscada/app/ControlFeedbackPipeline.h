#pragma once
#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/realtime/PointEvidencePlan.h"
#include <QTimer>
#include <deque>
#include <atomic>
namespace powercommscada::app {
// Single bounded worker; only authenticated live batches are eligible evidence.
class ControlFeedbackPipeline final {
public:
    ControlFeedbackPipeline(ControlHttpBackendFactory,ControlHttpApi::RuntimeProvider,bool enabled);
    ~ControlFeedbackPipeline();
    bool live(realtime::PointPartitionBatch);
    bool scopeUnavailable(realtime::PointPartitionIdentity,quint64 sessionEpoch,QSet<QString> points);
    bool evidence(std::shared_ptr<const realtime::PointEvidencePlan>,std::shared_ptr<realtime::EvidenceCommit>);
    void boundary(QString projectId,QString nodeId);
    void resume();
    void stop();
    bool healthy()const{return !m_lost.load();}
    quint64 rejectedCount()const{return m_rejected.load();}
private:
    bool submit(std::optional<realtime::PointPartitionBatch>,QSet<QString> unavailablePoints = {});
    void drain();
    ControlHttpBackendFactory m_backend;
    ControlHttpApi::RuntimeProvider m_runtime;
    bool m_enabled;
    QTimer m_timer;
    QThreadPool m_pool;
    QMutex m_mutex;
    struct Work {std::optional<realtime::PointPartitionBatch> batch;qsizetype bytes=0;QSet<QString> unavailablePoints;
        std::shared_ptr<const realtime::PointEvidencePlan> evidence;std::shared_ptr<realtime::EvidenceCommit> commit;};
    std::deque<Work> m_pending;
    qsizetype m_updates=0,m_bytes=0;
    bool m_running=false,m_stopping=true;
    std::atomic<bool> m_lost{false};
    std::atomic<quint64> m_rejected{0};
};
}
