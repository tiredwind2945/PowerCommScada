#pragma once
#include "powercommscada/realtime/PointStateJson.h"
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/realtime/PartitionedPointStore.h"
#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QJsonObject>
#include <QObject>

#include <functional>

namespace powercommscada::identity { class BoundedAuthenticationWorker; }

namespace powercommscada::app {

using realtime::pointStateJson;

/// 按当前会话逐次授权读取单点。快照读取回调始终在本对象所属线程调用。
class RealtimePointHttpApi final : public QObject
{
    Q_OBJECT
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    using SnapshotReader = std::function<realtime::PointPartitionView(
        QStringView nodeId, QStringView projectId)>;
    using PartitionedReader = std::function<std::optional<std::shared_ptr<realtime::PartitionedPointStore>>(
        QStringView nodeId, QStringView projectId)>;
    void setPartitionedReader(PartitionedReader reader) { m_partitionedReader = std::move(reader); }
    void setOutboundViewReader(SnapshotReader reader) { m_outboundViewReader = std::move(reader); }

    RealtimePointHttpApi(identity::BoundedAuthenticationWorker &worker,
                         SnapshotReader reader, QObject *parent = nullptr);
    QFuture<transport::HttpResponse> latestPoint(const transport::HttpRequest &request);

private:
    friend class RealtimePointWebSocketApi;
    QFuture<transport::HttpResponse> readPoint(const transport::HttpRequest &request,
                                              std::shared_ptr<bool> viewChanged);
    ScopeReadAccess m_scopeAccess;
    identity::BoundedAuthenticationWorker &m_worker;
    SnapshotReader m_reader;
    SnapshotReader m_outboundViewReader;
    PartitionedReader m_partitionedReader;
};

}  // namespace powercommscada::app
