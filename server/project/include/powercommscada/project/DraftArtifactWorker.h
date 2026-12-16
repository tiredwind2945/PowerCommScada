#pragma once

#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/IProjectRevisionRepository.h"

#include <QFuture>

#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::project {

struct DraftArtifactVersions
{
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 revisionRowVersion = 0;
    quint64 artifactRowVersion = 0;
    bool artifactCurrent = false;
    QString artifactFormat = QStringLiteral("legacy");
    bool bundlePreparationEnabled = false;
    bool iec104ControlInventoryRequired = false;
};

struct DraftArtifactSaveRequest
{
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 expectedRevisionRowVersion = 0;
    quint64 expectedArtifactRowVersion = 0;
    QByteArray runtimeModelJson;
    QString artifactFormat = QStringLiteral("legacy");
};

struct DraftCreateRequest
{
    QString projectId;
    QString revisionId;
    QString expectedActiveRevisionId;
    quint64 expectedProjectRowVersion = 0;
    QString changeNote;
};

struct DraftChannelCreateRequest
{
    Channel channel;
    quint64 expectedRevisionRowVersion = 0;
    quint64 expectedChannelRowVersion = 0;
};

struct DraftChannelListRequest
{
    QString projectId;
    QString revisionId;
    QString afterChannelId;
    int limit = 50;
};

struct DraftChannelDeleteRequest
{
    QString projectId;
    QString revisionId;
    QString channelId;
    quint64 expectedRevisionRowVersion = 0;
    quint64 expectedChannelRowVersion = 0;
};

struct DraftChannelPage
{
    quint64 revisionRowVersion = 0;
    QList<Channel> channels;
    QString nextAfterChannelId;
};

struct DraftPointCreateRequest
{
    LogicalPoint point;
    quint64 expectedRevisionRowVersion = 0;
    quint64 expectedPointRowVersion = 0;
    // Distinguish legacy requests that omit semantics from an explicit clear.
    bool stateSemanticsProvided = false;
    QString referencePointId;
    quint64 expectedReferenceRowVersion = 0;
    bool shiftGeneratedAddresses = false;
};

struct DraftPointPasteRequest
{
    QString projectId, revisionId, referencePointId;
    quint64 expectedRevisionRowVersion = 0;
    quint64 expectedReferenceRowVersion = 0;
    QVector<LogicalPoint> points;
};

struct DraftPointDeleteRequest
{
    QString projectId, revisionId, pointId;
    quint64 expectedRevisionRowVersion = 0;
    quint64 expectedPointRowVersion = 0;
};

struct DraftPointListRequest
{
    QString projectId;
    QString revisionId;
    QString afterPointId;
    QString channelId;
    QString searchText;
    QString pointKind;
    int limit = 50;
    int pageNumber = 0; // Zero keeps the bounded cursor API for internal callers.
    bool lastPage = false;
    quint64 expectedRevisionRowVersion = 0;
};

struct DraftPointPage
{
    quint64 revisionRowVersion = 0;
    QList<LogicalPoint> points;
    QString nextAfterPointId;
    int pageNumber = 0;
    int pageSize = 0;
    quint64 totalCount = 0;
    int totalPages = 0;
    QString afterPointId;
};

class IDraftArtifactOperations
{
public:
    virtual ~IDraftArtifactOperations() = default;
    virtual persistence::DbResult<DraftArtifactVersions> versions(
        QStringView projectId, QStringView revisionId, QStringView nodeId) = 0;
    virtual persistence::DbResult<NodeRuntimeArtifact> save(
        const DraftArtifactSaveRequest &request) = 0;
    virtual persistence::DbResult<DraftArtifactVersions> prepareBundle(
        const DraftArtifactSaveRequest &, const identity::CurrentSessionResult &)
    { return persistence::DbResult<DraftArtifactVersions>::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("分区发布未启用"), QStringLiteral("BUNDLE_PREPARATION_DISABLED"), false}); }
    virtual persistence::DbResult<ProjectRevision> createDraft(
        const DraftCreateRequest &request) = 0;
    virtual persistence::DbResult<std::optional<ProjectRevision>> findDraft(
        QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<DraftRevisionPage> listDrafts(
        const DraftRevisionListRequest &request) = 0;
    virtual persistence::DbResult<Channel> createChannel(
        const DraftChannelCreateRequest &request) = 0;
    virtual persistence::DbResult<Channel> updateChannel(
        const DraftChannelCreateRequest &request) = 0;
    virtual persistence::DbResult<DraftChannelPage> listChannels(
        const DraftChannelListRequest &request) = 0;
    virtual persistence::DbResult<quint64> deleteChannel(
        const DraftChannelDeleteRequest &request) = 0;
    virtual persistence::DbResult<std::optional<Channel>> findChannel(
        QStringView projectId, QStringView revisionId,
        QStringView channelId) = 0;
    virtual persistence::DbResult<LogicalPoint> createPoint(
        const DraftPointCreateRequest &request) = 0;
    virtual persistence::DbResult<LogicalPoint> updatePoint(
        const DraftPointCreateRequest &request) = 0;
    virtual persistence::DbResult<quint64> pastePoints(const DraftPointPasteRequest &, const std::function<bool()> &)
    { return persistence::DbResult<quint64>::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("粘贴点位不可用"), QStringLiteral("DRAFT_POINT_PASTE_UNAVAILABLE"), false}); }
    virtual persistence::DbResult<quint64> deletePoint(const DraftPointDeleteRequest &, const std::function<bool()> &)
    { return persistence::DbResult<quint64>::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("点位删除不可用"), QStringLiteral("DRAFT_POINT_DELETE_UNAVAILABLE"), false}); }
    virtual persistence::DbResult<DraftPointPage> listPoints(
        const DraftPointListRequest &request) = 0;
    virtual persistence::DbResult<std::optional<LogicalPoint>> findPoint(
        QStringView projectId, QStringView revisionId,
        QStringView pointId) = 0;
};

using DraftArtifactOperationsFactory =
    std::function<std::unique_ptr<IDraftArtifactOperations>(QString *)>;

enum class DraftArtifactSubmitStatus { Accepted, CapacityExceeded, NotRunning };
enum class DraftReadScope { ProjectEdit, ChannelEdit, PointEdit };

struct DraftArtifactWorkerMetrics
{
    qsizetype inFlight = 0;
    qsizetype queued = 0;
    quint64 processed = 0;
    quint64 rejectedCapacity = 0;
    quint64 rejectedShutdown = 0;
};

template<typename T> struct DraftArtifactSubmission
{
    DraftArtifactSubmitStatus status = DraftArtifactSubmitStatus::NotRunning;
    QFuture<persistence::DbResult<T>> result;
    bool accepted() const
    { return status == DraftArtifactSubmitStatus::Accepted && result.isValid(); }
};

// Owns draft database connections on one bounded thread. Authorization
// snapshots are checked again there before any repository access.
class BoundedDraftArtifactWorker final
{
public:
    explicit BoundedDraftArtifactWorker(DraftArtifactOperationsFactory factory);
    BoundedDraftArtifactWorker(DraftArtifactOperationsFactory factory,
                               unsigned long idleTimeoutMilliseconds);
    ~BoundedDraftArtifactWorker();
    BoundedDraftArtifactWorker(const BoundedDraftArtifactWorker &) = delete;
    BoundedDraftArtifactWorker &operator=(const BoundedDraftArtifactWorker &) = delete;

    bool start(QString *error = nullptr);
    bool stop(QString *error = nullptr);
    bool isRunning() const;
    DraftArtifactWorkerMetrics metrics() const;
    DraftArtifactSubmission<DraftArtifactVersions> submitVersions(
        QString projectId, QString revisionId, QString nodeId,
        identity::CurrentSessionResult session);
    DraftArtifactSubmission<DraftArtifactVersions> submitBundle(
        DraftArtifactSaveRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<NodeRuntimeArtifact> submitSave(
        DraftArtifactSaveRequest request,
        identity::CurrentSessionResult session);
    DraftArtifactSubmission<ProjectRevision> submitCreateDraft(
        DraftCreateRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<std::optional<ProjectRevision>> submitFindDraft(
        QString projectId, QString revisionId,
        identity::CurrentSessionResult session,
        DraftReadScope scope = DraftReadScope::ProjectEdit);
    DraftArtifactSubmission<DraftRevisionPage> submitListDrafts(
        DraftRevisionListRequest request,
        identity::CurrentSessionResult session);
    DraftArtifactSubmission<Channel> submitCreateChannel(
        DraftChannelCreateRequest request, identity::CurrentSessionResult session,
        bool update = false);
    DraftArtifactSubmission<DraftChannelPage> submitListChannels(
        DraftChannelListRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<quint64> submitDeleteChannel(
        DraftChannelDeleteRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<std::optional<Channel>> submitFindChannel(
        QString projectId, QString revisionId, QString channelId,
        identity::CurrentSessionResult session);
    DraftArtifactSubmission<LogicalPoint> submitCreatePoint(
        DraftPointCreateRequest request, identity::CurrentSessionResult session,
        bool update = false);
    DraftArtifactSubmission<quint64> submitPastePoints(
        DraftPointPasteRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<quint64> submitDeletePoint(
        DraftPointDeleteRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<DraftPointPage> submitListPoints(
        DraftPointListRequest request, identity::CurrentSessionResult session);
    DraftArtifactSubmission<std::optional<LogicalPoint>> submitFindPoint(
        QString projectId, QString revisionId, QString pointId,
        identity::CurrentSessionResult session);

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::project
