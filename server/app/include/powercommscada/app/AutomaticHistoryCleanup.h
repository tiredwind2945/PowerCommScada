#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include <QFutureWatcher>
#include <QJsonObject>
#include <QMutex>
#include <QThreadPool>
#include <QTimer>
#include <functional>

namespace powercommscada::app {
class AutomaticHistoryCleanup final : public QObject {
public:
    using Backend = std::function<persistence::DbResult<QJsonObject>(QStringView, bool, bool)>;
    explicit AutomaticHistoryCleanup(Backend backend);
    ~AutomaticHistoryCleanup() override;
    void start();
    void stop();
    QJsonObject status() const;
private:
    void dispatch();
    void completed();

    Backend m_backend;
    QThreadPool m_worker;
    QFutureWatcher<persistence::DbResult<QJsonObject>> m_result;
    QTimer m_timer;
    mutable QMutex m_mutex;
    QJsonObject m_status;
    QString m_batchId;
    qint64 m_sweepAge = 0;
    qint64 m_previousSweepAge = 0;
    int m_diskTicks = 0;
    bool m_running = false;
    bool m_reconciling = false;
};
}
