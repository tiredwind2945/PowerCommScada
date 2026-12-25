#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/IProjectRevisionRepository.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/HistorySelection.h"
#include "powercommscada/project/IEngineeringSetupRepository.h"
#include "powercommscada/screens/ScreenScene.h"

#include <QMutex>
#include <QThreadPool>
#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::app {

/// Domain facade owned by one screen worker task; no database handles cross this boundary.
class IScreenHttpBackend
{
public:
    virtual ~IScreenHttpBackend() = default;
    virtual persistence::DbResult<project::GraphVersionPage> graphVersions(
        QStringView projectId, quint64 beforeRevisionNumber) = 0;
    virtual persistence::DbResult<std::optional<project::ProjectRevision>> graphVersion(
        QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<equipment::EquipmentDirectoryRecord>> graphDirectory(
        QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<void> checkGraphPublication(
        QStringView projectId, QStringView revisionId, quint64 expectedRevisionRowVersion) = 0;
    virtual persistence::DbResult<project::ProjectRevision> restoreGraphVersion(
        const project::GraphRestoreRequest &, std::function<bool()> authorize) = 0;
    virtual persistence::DbResult<screens::ScreenBatchOperation> saveBatch(const screens::ScreenBatchRequest &, std::function<bool()> = {}) { return persistence::DbResult<screens::ScreenBatchOperation>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("批次不可用"), QStringLiteral("SCREEN_BATCH_UNAVAILABLE"), false}); }
    virtual persistence::DbResult<std::optional<screens::ScreenBatchOperation>> batchOperation(QStringView, QStringView) { return persistence::DbResult<std::optional<screens::ScreenBatchOperation>>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("批次不可用"), QStringLiteral("SCREEN_BATCH_UNAVAILABLE"), false}); }
    virtual persistence::DbResult<project::HistorySelectionPreview> historySelection(QStringView, QStringView) { return persistence::DbResult<project::HistorySelectionPreview>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("留史选点不可用"), QStringLiteral("HISTORY_SELECTION_UNAVAILABLE"), false}); }
    virtual persistence::DbResult<project::EngineeringWriteResult> saveHistorySelection(QStringView, QStringView, quint64,
        const QMap<QString, std::optional<history::HistoryRecordPolicy>> &, const project::EngineeringWriteContext &) {
        return persistence::DbResult<project::EngineeringWriteResult>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("留史选点不可用"), QStringLiteral("HISTORY_SELECTION_UNAVAILABLE"), false}); }

    virtual persistence::DbResult<std::optional<project::Project>> project(QStringView projectId) = 0;
    virtual persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView revisionId) = 0;
    virtual persistence::DbResult<QList<screens::ScreenSceneRecord>> list(QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<screens::ScreenSceneRecord>> find(QStringView projectId, QStringView revisionId, QStringView screenId) = 0;
    virtual persistence::DbResult<screens::ScreenSaveResult> save(const screens::ScreenSceneRecord &screen, quint64 expectedScreenRowVersion, quint64 expectedRevisionRowVersion, std::function<bool()> authorize = {}) = 0;
    virtual persistence::DbResult<bool> containsPoint(QStringView projectId, QStringView revisionId, const screens::ScreenPointReference &reference) = 0;
    virtual persistence::DbResult<std::optional<project::LogicalPoint>> findPoint(QStringView, QStringView) {
        return persistence::DbResult<std::optional<project::LogicalPoint>>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("点状态配置不可用"), QStringLiteral("POINT_SEMANTICS_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<QList<project::LogicalPoint>> listPoints(QStringView revisionId, QStringView afterPointId, int limit) = 0;
    virtual persistence::DbResult<QList<project::LogicalPoint>> searchPoints(
        QStringView revisionId, QStringView afterPointId, QStringView search, int limit)
    {
        if (search.isEmpty()) return listPoints(revisionId, afterPointId, limit);
        return persistence::DbResult<QList<project::LogicalPoint>>::failure(
            {persistence::DbErrorCode::Unavailable, QStringLiteral("点目录搜索暂不可用"),
                QStringLiteral("POINT_SEARCH_UNAVAILABLE"), false});
    }
    virtual persistence::DbResult<QStringList> pointNodes(const project::LogicalPoint &point) = 0;
};

using ScreenHttpBackendFactory = std::function<std::unique_ptr<IScreenHttpBackend>()>;
ScreenHttpBackendFactory createMySqlScreenHttpBackendFactory(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets);

/// Current authorization is evaluated inside a bounded task, before reads and again
/// before writes/response. Connections are created, used and released in that task.
class ScreenHttpApi final
{
public:
    static bool requiresEquipmentRead(const QJsonObject &scene);
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumBodyBytes = 2 * 1024 * 1024 + 4096;
    ScreenHttpApi(identity::BoundedAuthenticationWorker &auth, AuthenticationHttpPolicy policy,
                  ScreenHttpBackendFactory backend, bool graphicalScreensEnabled = true);
    ~ScreenHttpApi();
    QFuture<transport::HttpResponse> draft(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> published(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> saveDraft(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> pointOptions(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> batch(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> versions(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> historySelection(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> locationDraft(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> locationPublished(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> saveLocation(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> locationPoints(const transport::HttpRequest &request);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;

private:
    enum class Route { Draft, Published, Save, Points, Batch, Versions, HistorySelection,
                       LocationDraft, LocationPublished, LocationSave, LocationPoints };
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, Route route);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    ScreenHttpBackendFactory m_backend;
    const bool m_graphicalScreensEnabled;
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};

} // namespace powercommscada::app
