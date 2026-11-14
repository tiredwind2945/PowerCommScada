#pragma once
#include "powercommscada/app/AuditJournal.h"
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
namespace powercommscada::app {
// Projects authenticated, replaceable samples into durable audit facts. Never a
// substitute for a lossless source lifecycle/event transport.
class ForwardNetworkObservations final {
public:
    static constexpr qsizetype MaximumScopes=128,MaximumChannels=4096;
    static constexpr qint64 WindowMillis=60000;
    struct Stats {
        quint64 batches=0,invalid=0,capacityRejected=0,recordRejected=0,gapRecords=0,expired=0;
        qsizetype channels=0,scopes=0;
        QString description()const;
    };
    explicit ForwardNetworkObservations(identity::audit::AuditEventRecorder,
        std::function<qint64()> clock={},QString recorderGeneration={});
    bool observe(const QJsonObject &acceptedBatch,quint32 roundTripMillis);
    void invalidate(QStringView node,quint64 epoch,QStringView reason);
    void expire();
    Stats stats()const;
private:
    struct Entry {
        QJsonObject row;
        QMap<QString,quint64> counters,baseline;
        qint64 tick=0,receivedTick=0,windowStart=0;
        quint64 maximumGeneration=0;
        bool current=true;
    };
    struct Scope {
        QJsonObject envelope;
        quint64 epoch=0,sequence=0,lost=0;
        QHash<QString,Entry> entries;
    };
    identity::audit::AuditEvent event(const Scope &,const Entry &,QString action,
        QString phase,QString previous={},bool delta=false,qint64 duration=0)const;
    bool record(Scope &,identity::audit::AuditEvent);
    void gap(Scope &);
    void flushPartial(Scope &,Entry &);
    qint64 tick()const;
    mutable QMutex m_mutex;
    QHash<QString,Scope> m_scopes;
    identity::audit::AuditEventRecorder m_recorder;
    std::function<qint64()> m_clock;
    QElapsedTimer m_elapsed;
    QString m_generation;
    Stats m_stats;
};
std::unique_ptr<AuditJournal> createForwardNetworkJournal(AppConfig::IdentitySettings,
    std::shared_ptr<const ISecretProvider>,AppConfig::AuditJournalSettings spool={});
}
