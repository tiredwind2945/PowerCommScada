#pragma once
#include "AppConfig.h"
#include "SecretProvider.h"
#include "powercommscada/history/HistorySample.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/history/HistoryRecordSelector.h"
#include <QObject>
#include <functional>
#include <QMutex>
#include <QQueue>
#include <QThreadPool>
#include <QTimer>
#include <limits>
namespace powercommscada::app {
class CalculationHistoryWriter final : public QObject {
    Q_OBJECT
public:
    static constexpr qsizetype MaximumRecords=256,MaximumBytes=16*1024*1024;
    using Writer=std::function<persistence::DbResult<void>(const QJsonObject &)>;
    CalculationHistoryWriter(AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,QObject *parent=nullptr,Writer = {});
    ~CalculationHistoryWriter() override;
    bool submit(QJsonObject);
    void resume();void stop();
    bool healthy() const;
    quint64 rejectedCount() const;
    QString lastFailureCode() const;
signals:
    void sampleRejected(const QString &projectId,const QString &pointId,const QString &code);
private:
    void dispatch();
    struct DurableCycle {persistence::DbResult<void> result;bool accepted=false;QJsonObject rejected;};
    DurableCycle durableCycle(const std::optional<QJsonObject> &,bool seal=false);
    persistence::DbResult<void> write(const QJsonObject &);
    AppConfig::IdentitySettings m_settings;std::shared_ptr<const ISecretProvider> m_secrets;
    mutable QMutex m_mutex;QQueue<QJsonObject> m_queue;qsizetype m_bytes=0;bool m_stopping=false,m_busy=false,m_failed=false;
    Writer m_writer;QString m_lastFailureCode;
    QString m_runId,m_localLossCode;bool m_clockRegressed=false;realtime::UtcInstant m_minimumAcceptedAt{std::numeric_limits<qint64>::min(),0};
    quint64 m_rejected=0;QThreadPool m_pool;QTimer m_retry;
    struct Previous {history::HistorySample sample;history::HistoryRecordPolicy policy;};
    bool m_lastWriteFiltered=false;
    QHash<QString,Previous> m_previous; // Accessed only by the one serial writer.
};
}
