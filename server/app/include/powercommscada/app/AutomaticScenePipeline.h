#pragma once
#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/rules/AutomaticScenes.h"
#include "powercommscada/realtime/PointEvidencePlan.h"
#include <atomic>
#include <deque>
namespace powercommscada::app {
class AutomaticScenePipeline final {
public:
    static constexpr qsizetype MaximumJobs=64, MaximumUpdates=8192, MaximumBytes=8*1024*1024;
    static constexpr qsizetype MaximumTrackedSources=8192;
    using AlarmPermit = std::function<QString(const alarm::AlarmTransition &)>;
    using AlarmDependencies = std::function<QSet<realtime::PointDependencySource>(const alarm::AlarmTransition &,QStringView permit)>;
    AutomaticScenePipeline(ControlHttpBackendFactory,ControlHttpApi::RuntimeProvider,ControlHttpApi::Dispatch,bool enabled,AlarmPermit permit = {},bool protocolEnabled = false,AlarmDependencies dependencies = {});
    ~AutomaticScenePipeline();
    bool live(realtime::PointPartitionBatch);
    // Points have already been resolved from a verified scope record. Optional
    // samples are recovery baselines, never observations eligible to trigger.
    bool coverageBoundary(realtime::PointPartitionBatch baselines,QSet<QString> points);
    bool evidence(std::shared_ptr<const realtime::PointEvidencePlan>,std::shared_ptr<realtime::EvidenceCommit>);
    bool alarm(const alarm::AlarmTransition &,quint64 epoch);
    void invalidate();
    void stop();
    void resume();
    quint64 rejectedCount()const{return m_rejected.load();}
    quint64 completedCount()const{return m_completed.load();}
private:
    struct RecoveryWindow { QString stopSceneId; QByteArray fingerprint; quint64 sourceGeneration; QDateTime deadline; };
    struct Work { realtime::PointPartitionBatch batch; std::optional<alarm::AlarmTransition> transition; quint64 generation=0; qsizetype bytes=0; QString alarmPermit; QSet<QString> boundaryPoints; quint64 admission=0; QSet<realtime::PointDependencySource> alarmDependencies;
        QVector<Work> steps;std::shared_ptr<realtime::EvidenceCommit> commit;qsizetype records=0;
        std::shared_ptr<const RecoveryWindow> recovery; };
    struct SourceStamp {
        realtime::PointPartitionIdentity identity;
        quint64 epoch=0, sourceGeneration=0, sequence=0;
        QString bindingId;
        std::optional<bool> booleanValue;
        realtime::UtcInstant received;
        quint64 unchangedSinceAdmission=0, unchangedSinceSequence=0;
    };
    struct ActiveRun { control::ControlSceneTrigger trigger; SourceStamp source; quint64 serial=0; bool valid=false; QSet<realtime::PointDependencySource> dependencies; };
    bool submit(Work);
    void observeLocked(const realtime::PointPartitionBatch &);
    bool modeContinuous(const control::ControlTarget &,const control::ControlRuntimeState &,const Work &,
        const realtime::PointPartitionUpdate &,const rules::AutomaticScenes::Edge &);
    quint64 beginPointRunLocked(const control::ControlSceneTrigger &,const Work &,const realtime::PointPartitionUpdate &,
        const QSet<realtime::PointDependencySource> &,const rules::AutomaticScenes::Edge &);
    void markRecoveryWindow(const Work &,quint64 afterAdmission,const RecoveryWindow &);
    bool pointRunValid(quint64);
    void endPointRun(quint64);
    void drain();
    void process(const Work &);
    void execute(IControlHttpBackend &,const control::ControlTargetSet &,const control::ControlScene &,const Work &,
        const realtime::PointPartitionUpdate &,const rules::AutomaticScenes::Edge &,quint64 continuity);
    ControlHttpBackendFactory m_backend;
    ControlHttpApi::RuntimeProvider m_runtime;
    ControlHttpApi::Dispatch m_dispatch;
    bool m_enabled;
    bool m_protocolEnabled;
    AlarmPermit m_alarmPermit;
    AlarmDependencies m_alarmDependencies;
    QThreadPool m_pool;
    QMutex m_mutex;
    std::deque<Work> m_pending;
    QHash<QString,SourceStamp> m_latestSources;
    QHash<QString,quint64> m_scopeChanges;
    quint64 m_admission=0;
    std::optional<ActiveRun> m_activeRun;
    quint64 m_runSerial=0;
    qsizetype m_updates=0,m_bytes=0;
    bool m_running=false,m_stopping=false;
    std::atomic<quint64> m_generation{1},m_rejected{0},m_completed{0};
    quint64 m_baselineGeneration=0; // Single drain worker owns this and the edge detector.
    rules::AutomaticScenes m_edges;
    struct DependencyPlan {QByteArray fingerprint;std::shared_ptr<const realtime::PointDependencyIndex> index;};
    QHash<QString,DependencyPlan> m_dependencyPlans; // Sole drain worker owns immutable plans.
};
}
