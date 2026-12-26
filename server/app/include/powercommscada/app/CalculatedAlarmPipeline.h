#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/alarm/IAlarmRuntimeRepository.h"
#include <QObject>
#include <QFuture>
#include <QMutex>
#include <QThreadPool>
#include <QWaitCondition>
#include <chrono>
#include <deque>
#include <map>
namespace powercommscada::app {
class ICalculatedAlarmBackend {
public:
    virtual ~ICalculatedAlarmBackend()=default;
    virtual persistence::DbResult<QVector<alarm::AlarmRule>> rules(QStringView project,QStringView revision)=0;
    virtual alarm::IAlarmRuntimeRepository &runtime()=0;
};
// Independent center source: no Forward replay, notification or control observer.
class CalculatedAlarmPipeline final:public QObject {
public:
    using BackendFactory=std::function<persistence::DbResult<std::unique_ptr<ICalculatedAlarmBackend>>() >;
    using FailureHandler=std::function<void(QStringView,QStringView)>;
    static constexpr qsizetype MaximumPendingJobs=128,MaximumPendingBytes=16*1024*1024,MaximumRuntimeRules=1024;
    CalculatedAlarmPipeline(AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,FailureHandler={},QObject *parent=nullptr);
    CalculatedAlarmPipeline(BackendFactory,FailureHandler={},QObject *parent=nullptr);
    ~CalculatedAlarmPipeline() override;
    // current is a thread-safe admission/execution-generation fence. It must
    // remain valid for an accepted earlier result while later results queue.
    bool observe(QJsonObject,std::function<bool()> current,bool boundary=false);
    QFuture<persistence::DbResult<alarm::AlarmRuntimeRecord>> acknowledge(alarm::AlarmRule,
        alarm::AlarmAcknowledgement,quint64 expected,std::function<bool()> authorize);
    bool current(const alarm::AlarmRule &) const;
    void resume();
    void stop();
    quint64 rejectedCount()const;
    quint64 failureCount()const;
private:
    struct Work {
        QString project,point,revision;
        QJsonObject evidence;
        bool boundary=false;
        qsizetype bytes=0;
        std::function<bool()> guard;
        std::function<bool(std::unique_ptr<ICalculatedAlarmBackend> &,qint64 *)> acknowledgement;
        std::function<void()> cancel;
        std::chrono::steady_clock::time_point queued;
    };
    struct NoRules {
        QString revision, execution;
    };
    bool submit(Work);
    void drain();
    bool running()const;
    void failSource(QStringView project,QStringView point);
    BackendFactory m_backend;
    FailureHandler m_failure;
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    QWaitCondition m_workAvailable;
    // Only worker-confirmed negative matches. Full cache falls back to FIFO.
    QHash<QString, NoRules> m_noRules;
    std::deque<Work> m_pending;
    QHash<QString,qsizetype> m_sourcePending;
    QHash<QString,QString> m_current;
    QHash<QString,std::function<bool()>> m_executionProofs;
    std::map<QString,std::unique_ptr<alarm::AlarmStateMachine>> m_machines;
    qsizetype m_bytes=0, m_peakJobs=0, m_peakBytes=0;
    quint64 m_rejected=0,m_failures=0;
    bool m_stopping=false,m_draining=false,m_overflow=false;
};
}
