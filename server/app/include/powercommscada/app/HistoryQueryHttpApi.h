#pragma once
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/history/IHistorySampleRepository.h"
#include "powercommscada/history/EventHistorySample.h"
#include "powercommscada/transport/HttpTypes.h"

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
    void setEventReader(EventReader reader) { m_eventReader = std::move(reader); }
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qint64 MaximumAuthenticationWaitMilliseconds = 2000;
    static constexpr qint64 MaximumTaskMilliseconds = 20000;

    HistoryQueryHttpApi(identity::BoundedAuthenticationWorker &auth,
                        Reader reader, QObject *parent = nullptr);
    ~HistoryQueryHttpApi() override;
    QFuture<transport::HttpResponse> query(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> queryEvents(const transport::HttpRequest &request);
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
        QString projectId, QStringList pointIds, bool trend, ReadOperation operation);
    identity::BoundedAuthenticationWorker &m_auth;
    Reader m_reader;
    EventReader m_eventReader;
    QFuture<transport::HttpResponse> queryImpl(const transport::HttpRequest &, bool events);
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};

}  // namespace powercommscada::app
