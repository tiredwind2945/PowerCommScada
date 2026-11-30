#include "powercommscada/app/AutomaticHistoryCleanup.h"
#include <QDateTime>
#include <QLoggingCategory>
#include <QtConcurrent/QtConcurrentRun>
#include <QUuid>

namespace powercommscada::app {
namespace {
Q_LOGGING_CATEGORY(cleanupLog, "scada.history.retention")
}

AutomaticHistoryCleanup::AutomaticHistoryCleanup(Backend backend) : m_backend(std::move(backend))
{
    m_worker.setMaxThreadCount(1);
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer,&QTimer::timeout,this,&AutomaticHistoryCleanup::dispatch);
    connect(&m_result,&QFutureWatcherBase::finished,this,&AutomaticHistoryCleanup::completed);
}

AutomaticHistoryCleanup::~AutomaticHistoryCleanup()
{
    stop();
}

void AutomaticHistoryCleanup::start()
{
    if (m_running) return;
    m_running = true;
    // A restart also observes a full interval before admitting a new batch.
    m_timer.start(1000);
}

void AutomaticHistoryCleanup::stop()
{
    m_running = false;
    m_timer.stop();
    m_worker.waitForDone();
}

QJsonObject AutomaticHistoryCleanup::status() const
{
    QMutexLocker lock(&m_mutex);
    return m_status;
}

void AutomaticHistoryCleanup::dispatch()
{
    if (!m_running) return;
    if (m_batchId.isEmpty()) m_batchId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const bool disk = !m_reconciling && m_diskTicks++ % 30 == 0;
    m_result.setFuture(QtConcurrent::run(&m_worker,
        [backend=m_backend,batch=m_batchId,reconcile=m_reconciling,disk] {
            return backend(batch,reconcile,disk);
        }));
}

void AutomaticHistoryCleanup::completed()
{
    const auto result = m_result.result();
    QJsonObject sample;
    int delay = 1000;
    if (!result) {
        m_reconciling = m_reconciling || result.error().code == persistence::DbErrorCode::CommitResultUnknown;
        sample = {{"state", m_reconciling ? "reconciling" : "blocked"}, {"reason",result.error().diagnosticCode}};
        delay = 5000;
    } else if (m_reconciling) {
        m_reconciling = false;
        if (result.value().value("state") == QJsonValue("committed")) m_batchId.clear();
        sample = {{"state","running"},{"reason",""}};
    } else {
        m_batchId.clear();
        sample = result.value();
        if (sample.value("state") == QJsonValue("blocked")) delay = 5000;
    }
    bool changed = false;
    {
        QMutexLocker lock(&m_mutex);
        const auto previousState = m_status.value("state"), previousReason = m_status.value("reason");
        const auto previousDisk = m_status.value("mysqlDisk").toObject().value("state");
        if (sample.value("state") == QJsonValue("disabled")) {
            m_sweepAge = 0;
            m_previousSweepAge = 0;
            m_status.remove("lastSuccessAt");
        }
        if (sample.contains("overdueSeconds")) {
            m_sweepAge = qMax(m_sweepAge,sample.take("overdueSeconds").toString().toLongLong());
            if (sample.take("sweepComplete").toBool()) {
                m_previousSweepAge = m_sweepAge;
                m_sweepAge = 0;
            }
        }
        sample.remove("deleted");
        for (auto it = sample.constBegin(); it != sample.constEnd(); ++it) m_status.insert(it.key(),it.value());
        m_status.insert("overdueSeconds",QString::number(qMax(m_sweepAge,m_previousSweepAge)));
        m_status.insert("sampledAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        changed = previousState != m_status.value("state") || previousReason != m_status.value("reason")
            || previousDisk != m_status.value("mysqlDisk").toObject().value("state");
        sample = m_status;
    }
    const auto diskState = sample.value("mysqlDisk").toObject().value("state").toString();
    if (changed && (sample.value("state") == QJsonValue("blocked")
        || sample.value("state") == QJsonValue("reconciling") || diskState == u"warning" || diskState == u"critical"))
        qCWarning(cleanupLog).noquote() << sample.value("state").toString() << sample.value("reason").toString() << diskState;
    if (m_running) m_timer.start(delay);
}
}
