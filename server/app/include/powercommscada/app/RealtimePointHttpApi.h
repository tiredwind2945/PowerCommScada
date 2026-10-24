#pragma once
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QJsonObject>
#include <QObject>

#include <functional>

namespace powercommscada::identity { class BoundedAuthenticationWorker; }

namespace powercommscada::app {

QJsonObject pointStateJson(const realtime::PointState &point);

/// 按当前会话逐次授权读取单点。快照读取回调始终在本对象所属线程调用。
class RealtimePointHttpApi final : public QObject
{
    Q_OBJECT
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    using SnapshotReader = std::function<std::shared_ptr<const realtime::PointPartitionSnapshot>(
        QStringView nodeId, QStringView projectId)>;

    RealtimePointHttpApi(identity::BoundedAuthenticationWorker &worker,
                         SnapshotReader reader, QObject *parent = nullptr);
    QFuture<transport::HttpResponse> latestPoint(const transport::HttpRequest &request);

private:
    ScopeReadAccess m_scopeAccess;
    identity::BoundedAuthenticationWorker &m_worker;
    SnapshotReader m_reader;
};

}  // namespace powercommscada::app
