#pragma once
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/history/IHistorySampleRepository.h"
#include "powercommscada/history/EventHistorySample.h"
#include "powercommscada/history/HistoryRetention.h"
#include "powercommscada/history/RetentionTask.h"
#include <QTimer>
#include <QDeadlineTimer>
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/transport/HttpTypes.h"
#include "powercommscada/identity/audit/AuditEvent.h"

#include <QFuture>
#include <QMutex>
#include <QObject>
#include <QThreadPool>
#include <QStringList>

#include <functional>

namespace powercommscada::identity { class BoundedAuthenticationWorker; }

namespace powercommscada::app {

struct HistoryQuery
{
    QString projectId;
    QString pointId;
    realtime::UtcInstant from;
    realtime::UtcInstant through;
    qsizetype limit = 100;
    std::optional<history::HistorySampleCursor> after;
    std::optional<history::EventHistoryCursor> eventAfter;
    bool newestFirst = false;
    std::function<bool(QStringView)> canReadEventPoint;
};

/// 有界任务内在读取前和返回前重读当前会话与点范围授权。
/// 连接在读取线程内创建、使用和释放；不依赖主线程认证 continuation。
class HistoryQueryHttpApi final : public QObject
{
    Q_OBJECT
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    using Reader = std::function<persistence::DbResult<QVector<history::HistorySample>>(
        const HistoryQuery &)>;
    using EventReader = std::function<persistence::DbResult<QVector<history::EventHistorySample>>(
        const HistoryQuery &)>;
    using SnapshotReaderFactory = std::function<persistence::DbResult<Reader>()>;
    using SnapshotEventReaderFactory = std::function<persistence::DbResult<EventReader>()>;
    using RetentionFactory = std::function<persistence::DbResult<std::unique_ptr<history::IHistoryRetentionRepository>>()>;
    using RetentionTaskFactory=std::function<persistence::DbResult<std::unique_ptr<history::IRetentionTaskRepository>>()>;
    void setRetentionTaskBackend(RetentionTaskFactory backend){m_retentionTasks=std::move(backend);}
    using ExportAuditor = std::function<bool(const identity::audit::AuditEvent &)>;
    void setSnapshotReaders(SnapshotReaderFactory reader, SnapshotEventReaderFactory events) {
        m_snapshotReader = std::move(reader); m_snapshotEvents = std::move(events);
    }
    void setRetentionBackend(RetentionFactory backend, QSet<QString> origins) {
        m_retentionBackend=std::move(backend);m_retentionPolicy.allowedOrigins=std::move(origins);
    }
    void setExportAuditor(ExportAuditor audit) { m_exportAuditor = std::move(audit); }
    static constexpr qsizetype MaximumExportPages = 64;
    static constexpr qsizetype ExportPageRows = 500;
    static constexpr qsizetype MaximumExportBytes = 16 * 1024 * 1024;
    static constexpr qint64 ExportScanMilliseconds = 10000;
    void setEventReader(EventReader reader) { m_eventReader = std::move(reader); }
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qint64 MaximumAuthenticationWaitMilliseconds = 2000;
    static constexpr qint64 MaximumTaskMilliseconds = 20000;

    HistoryQueryHttpApi(identity::BoundedAuthenticationWorker &auth,
                        Reader reader, QObject *parent = nullptr);
    ~HistoryQueryHttpApi() override;
    QFuture<transport::HttpResponse> query(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> queryEvents(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> retentionTasks(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> retention(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> aggregate(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> exportPoints(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> exportEvents(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> trends(const transport::HttpRequest &request);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;

private:
    ScopeReadAccess m_scopeAccess;
    using Reauthorize = std::function<std::optional<transport::HttpResponse>()>;
    using ReadOperation = std::function<transport::HttpResponse(const Reauthorize &)>;
    QFuture<transport::HttpResponse> readAuthorized(const transport::HttpRequest &,
        QString projectId, QStringList pointIds, bool trend, ReadOperation operation, QString exportPermission = {},
        std::shared_ptr<identity::CurrentSessionResult> sessionSink = {},
        std::shared_ptr<QHash<QString,QStringList>> calculatedClosures = {},
        std::shared_ptr<QStringList> listedEventPoints = {});
    identity::BoundedAuthenticationWorker &m_auth;
    Reader m_reader;
    EventReader m_eventReader;
    SnapshotReaderFactory m_snapshotReader;
    SnapshotEventReaderFactory m_snapshotEvents;
    ExportAuditor m_exportAuditor;
    RetentionFactory m_retentionBackend;
    RetentionTaskFactory m_retentionTasks;
    struct RetentionRun {
        transport::HttpRequest request;
        bool busy=false;
        QDeadlineTimer nextStep{0,Qt::PreciseTimer};
        quint64 generation=0;
    };
    QHash<QString,RetentionRun> m_retentionRuns;QTimer m_retentionTimer;
    QHash<QString,quint64> m_retentionSlots; // guarded by m_mutex, including queued admissions
    quint64 m_retentionSlotSequence=0;
    void releaseRetentionRun(const QString &key,quint64 generation);
    void runRetentionTasks();
    QFuture<transport::HttpResponse> retentionTaskRequest(const transport::HttpRequest &,bool internal,quint64 generation=0);
    AuthenticationHttpPolicy m_retentionPolicy;
    persistence::DbResult<QJsonValue> retainedFrom(const HistoryQuery &, bool events);
    QFuture<transport::HttpResponse> exportQuery(const transport::HttpRequest &, bool events);
    QFuture<transport::HttpResponse> queryImpl(const transport::HttpRequest &, bool events);
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};

}  // namespace powercommscada::app
