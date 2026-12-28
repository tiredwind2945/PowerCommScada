#pragma once
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/realtime/PartitionedPointStore.h"
#include "powercommscada/transport/HttpTypes.h"

#include <QElapsedTimer>
#include <QFuture>
#include <QJsonObject>
#include <QObject>
#include <QVector>
#include <QMap>

#include <array>
#include <bitset>
#include <functional>
#include <optional>

namespace powercommscada::identity { class BoundedAuthenticationWorker; }

namespace powercommscada::app {

struct AuthenticationHttpPolicy;

struct RealtimePointSetReference
{
    QString nodeId;
    QString pointId;
};

struct RealtimePointSetQuery
{
    QString projectId;
    QVector<RealtimePointSetReference> points;
    QString expectedRevision;
    QMap<QString, QVector<RealtimePointSetReference>> summaryGroups;
};

/// 一次当前会话读取授权一个有界点集；任一点无权时，不读取或返回部分结果。
/// SnapshotReader 只在本对象所属线程调用，不接触数据库或设备。
class RealtimePointSetHttpApi final : public QObject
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
    static constexpr qsizetype MaximumPoints = 32;
    static constexpr qsizetype MaximumQueryCharacters = 16384;
    static constexpr qsizetype MaximumResponseBytes = 512 * 1024;
    static constexpr int ResponseTimeoutMilliseconds = 5000;

    RealtimePointSetHttpApi(identity::BoundedAuthenticationWorker &worker,
                            SnapshotReader reader, QObject *parent = nullptr);
    QFuture<transport::HttpResponse> summarize(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> summarizeHome(const transport::HttpRequest &request,
                                                   const AuthenticationHttpPolicy &policy);
    QFuture<transport::HttpResponse> latestPoints(const transport::HttpRequest &request);
    // Internal only: references resolved from an authorized published screen.
    QFuture<transport::HttpResponse> latestScreenPoints(const transport::HttpRequest &request,
        const RealtimePointSetQuery &query, bool requiresEquipmentRead);
    static std::optional<RealtimePointSetQuery> parseQuery(
        const transport::HttpRequest &request);
    static bool hasSessionCookie(const transport::HttpRequest &request);

private:
    // Only the socket adapter retains a query validated at admission. It
    // still goes through the same per-read session, scope and outbound gates.
    friend class RealtimePointSetWebSocketApi;
    struct ReadTiming {
        QElapsedTimer elapsed;
        bool viewChanged = false;
        qint64 sessionMicros = -1;
        qint64 sessionQueueMicros = -1, sessionBackendMicros = -1;
        qint64 scopeMicros = 0;
        // Query order, current readings only. No extra snapshot or JSON parse.
        std::array<realtime::UtcInstant, MaximumPoints> received{};
        // Only the socket adapter counts matching notifications before the
        // authorization callback. Do not retain IDs, values or extra snapshots.
        std::bitset<MaximumPoints> pendingPoints;
        qint64 pendingUpdates = 0;
        qint64 firstPendingMillis = 0, lastPendingMillis = 0;
    };
    enum class ReadContext { PointSet, Screen, EquipmentScreen };
    using GroupRequirements = QHash<QString, QHash<QString, QJsonObject>>;
    QFuture<transport::HttpResponse> readPoints(const transport::HttpRequest &, const RealtimePointSetQuery &,
                                                ReadContext context, GroupRequirements requirements = {},
                                                std::shared_ptr<ReadTiming> timing = {});
    ScopeReadAccess m_scopeAccess;
    identity::BoundedAuthenticationWorker &m_worker;
    SnapshotReader m_reader;
    SnapshotReader m_outboundViewReader;
    PartitionedReader m_partitionedReader;
};

} // namespace powercommscada::app
