#pragma once
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QObject>
#include <QVector>

#include <functional>
#include <optional>

namespace powercommscada::identity { class BoundedAuthenticationWorker; }

namespace powercommscada::app {

struct RealtimePointSetReference
{
    QString nodeId;
    QString pointId;
};

struct RealtimePointSetQuery
{
    QString projectId;
    QVector<RealtimePointSetReference> points;
};

/// 一次当前会话读取授权一个有界点集；任一点无权时，不读取或返回部分结果。
/// SnapshotReader 只在本对象所属线程调用，不接触数据库或设备。
class RealtimePointSetHttpApi final : public QObject
{
    Q_OBJECT
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    using SnapshotReader = std::function<std::shared_ptr<const realtime::PointPartitionSnapshot>(
        QStringView nodeId, QStringView projectId)>;
    static constexpr qsizetype MaximumPoints = 32;
    static constexpr qsizetype MaximumQueryCharacters = 16384;
    static constexpr qsizetype MaximumResponseBytes = 512 * 1024;
    static constexpr int ResponseTimeoutMilliseconds = 5000;

    RealtimePointSetHttpApi(identity::BoundedAuthenticationWorker &worker,
                            SnapshotReader reader, QObject *parent = nullptr);
    QFuture<transport::HttpResponse> latestPoints(const transport::HttpRequest &request);
    static std::optional<RealtimePointSetQuery> parseQuery(
        const transport::HttpRequest &request);
    static bool hasSessionCookie(const transport::HttpRequest &request);

private:
    ScopeReadAccess m_scopeAccess;
    identity::BoundedAuthenticationWorker &m_worker;
    SnapshotReader m_reader;
};

} // namespace powercommscada::app
