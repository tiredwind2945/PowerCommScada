#include "powercommscada/app/BusinessSelectionHttpApi.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/ProjectHttpApi.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/app/HistoryQueryHttpApi.h"
#include "powercommscada/app/RealtimePointWebSocketApi.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/transport/QtHttpTransport.h"
#include "powercommscada/transport/IWebSocketPeer.h"
#include "powercommscada/project/PublicationPreparationWorker.h"
#include "powercommscada/project/DraftArtifactWorker.h"
#include "powercommscada/identity/Authorization.h"
#include <QCryptographicHash>
#include <QJsonArray>

#include <QJsonDocument>
#include <QFutureWatcher>
#include <QEventLoop>
#include <QTimer>
#include <QThread>
#include <QSignalSpy>
#include <QPromise>
#include <QPointer>
#include <QNetworkRequest>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QWebSocket>
#include <QTest>
#include <QTemporaryDir>
#include <QFile>
#include "../../server/web/WebBuildManifest.h"

#include <memory>
#include <atomic>
#include <stdexcept>

using namespace powercommscada;

namespace {

struct BackendState
{
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::WorkspaceAccessResult workspaceAccess;
    identity::IssuedSession issued;
    QString sourceKey;
    bool loggedIn = false;
    bool allowUserLookup = true;
    std::atomic<int> currentSessionCalls{0};
    std::atomic<int> revokePublishOnCurrentSessionCall{0};
};

class FakeWebSocketPeer final : public transport::IWebSocketPeer
{
public:
    qint64 backlog = 0;
    QVector<QByteArray> sent;
    bool closed = false;
    bool sendText(const QByteArray &utf8) override
    {
        sent.push_back(utf8);
        return true;
    }
    qint64 queuedBytes() const override { return backlog; }
    void close() override
    {
        if (closed) return;
        closed = true;
        emit disconnected();
    }
};

identity::WorkspaceDefinition workspace()
{
    return {QStringLiteral("ops"), QStringLiteral("运行监控"),
            QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
            QStringLiteral("monitor"), 10, true};
}

class FakeIdentityBackend final : public identity::IIdentityBackend
{
public:
    explicit FakeIdentityBackend(std::shared_ptr<BackendState> state)
        : m_state(std::move(state))
    {
    }

    identity::AuthenticationResult authenticate(
        identity::AuthenticationRequest request) override
    {
        m_state->sourceKey = request.sourceKey;
        if (request.username != QStringLiteral("test-operator")
            || request.password != QStringLiteral("unit-test-password")) {
            return {identity::AuthenticationOutcome::InvalidCredentials,
                    identity::AuthenticationDiagnostic::CredentialsRejected,
                    std::nullopt};
        }
        const auto issued = identity::SessionTokenService{}.issue(
            m_state->user, request.nowUtc);
        if (!issued)
            return {};
        m_state->issued = *issued;
        m_state->loggedIn = true;
        identity::AuthenticationSuccess success;
        success.user = m_state->user;
        success.authorization = m_state->authorization;
        success.issuedSession = *issued;
        success.workspaceAccess = m_state->workspaceAccess;
        success.validatedReturnPath = request.returnPath;
        return {identity::AuthenticationOutcome::Success,
                identity::AuthenticationDiagnostic::None,
                std::move(success)};
    }

    identity::CurrentSessionResult currentSession(
        identity::CurrentSessionRequest request) override
    {
        const int call = ++m_state->currentSessionCalls;
        if (call == m_state->revokePublishOnCurrentSessionCall.load())
            for (auto &binding : m_state->authorization.bindings)
                binding.permissions.remove(QStringLiteral("project.publish"));
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken) {
            return {identity::CurrentSessionOutcome::InvalidSession,
                    identity::CurrentSessionDiagnostic::SessionNotFound,
                    std::nullopt};
        }
        m_state->issued.record.lastActivityAtUtc = request.nowUtc;
        m_state->issued.record.idleExpiresAtUtc = identity::SessionTokenService::noTimeoutMarker();
        m_state->issued.record.absoluteExpiresAtUtc = identity::SessionTokenService::noTimeoutMarker();
        ++m_state->issued.record.rowVersion;
        identity::CurrentSessionSuccess success;
        success.session = m_state->issued.record;
        success.user = m_state->user;
        success.authorization = m_state->authorization;
        success.workspaceAccess = m_state->workspaceAccess;
        return {identity::CurrentSessionOutcome::Success,
                identity::CurrentSessionDiagnostic::None,
                std::move(success), request.nowUtc};
    }

    identity::LogoutResult logout(identity::LogoutRequest request) override
    {
        if (request.rawToken == m_state->issued.rawToken)
            m_state->loggedIn = false;
        return {identity::LogoutOutcome::Success,
                identity::LogoutDiagnostic::None};
    }

    identity::UserLookupResult lookupUser(
        identity::UserLookupRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken)
            return {identity::UserLookupOutcome::InvalidSession, std::nullopt};
        if (!m_state->allowUserLookup)
            return {identity::UserLookupOutcome::Forbidden, std::nullopt};
        if (request.projectId != QStringLiteral("project-1")
            || request.userId != m_state->user.userId)
            return {identity::UserLookupOutcome::NotFound, std::nullopt};
        return {identity::UserLookupOutcome::Success, m_state->user};
    }

    identity::UserDirectoryResult listUsers(
        identity::UserDirectoryRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken)
            return {identity::UserLookupOutcome::InvalidSession, {}, {}};
        if (!m_state->allowUserLookup)
            return {identity::UserLookupOutcome::Forbidden, {}, {}};
        if (request.projectId != QStringLiteral("project-1"))
            return {identity::UserLookupOutcome::Forbidden, {}, {}};
        if (!request.afterUserId.isEmpty())
            return {identity::UserLookupOutcome::Success, {}, {}};
        return {identity::UserLookupOutcome::Success,
                {m_state->user}, {}};
    }

    identity::ProjectDirectoryResult listProjects(
        identity::ProjectDirectoryRequest request) override
    {
        if (!m_state->loggedIn || request.rawToken != m_state->issued.rawToken)
            return {identity::ProjectDirectoryOutcome::InvalidSession, {}, {}};
        if (!m_state->allowUserLookup)
            return {identity::ProjectDirectoryOutcome::Forbidden, {}, {}};
        if (!request.afterProjectId.isEmpty())
            return {identity::ProjectDirectoryOutcome::Success, {}, {}};
        identity::AuthorizedProjectSummary project;
        project.projectId = QStringLiteral("project-1");
        project.name = QStringLiteral("测试工程");
        project.status = QStringLiteral("pending_activation");
        return {identity::ProjectDirectoryOutcome::Success, {project}, {}};
    }

private:
    std::shared_ptr<BackendState> m_state;
};

std::shared_ptr<BackendState> state()
{
    auto result = std::make_shared<BackendState>();
    result->user.userId = QStringLiteral("user-001");
    result->user.username = QStringLiteral("epacs");
    result->user.normalizedUsername = QStringLiteral("epacs");
    result->user.displayName = QStringLiteral("系统管理员");
    result->user.authzVersion = 7;
    result->user.rowVersion = 1;
    result->user.createdAtUtc = QDateTime::currentDateTimeUtc().addDays(-1);
    result->user.updatedAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    result->authorization.authzVersion = 7;
    result->workspaceAccess.decision =
        identity::WorkspaceEntryDecision::EnterSingle;
    result->workspaceAccess.availableWorkspaces = {workspace()};
    return result;
}

transport::HttpRequest request(QString method, QString path)
{
    transport::HttpRequest result;
    result.method = std::move(method);
    result.path = std::move(path);
    result.requestId = QStringLiteral("request-001");
    result.peerAddress = QStringLiteral("127.0.0.1");
    result.headers.insert(QStringLiteral("origin"),
                          QStringLiteral("https://scada.example.com"));
    return result;
}

QVector<QByteArray> responseHeaders(const transport::HttpResponse &response,
                                    QByteArrayView name)
{
    QVector<QByteArray> values;
    for (const auto &header : response.headers) {
        if (header.first.compare(QByteArray(name.data(), name.size()),
                                 Qt::CaseInsensitive) == 0) {
            values.push_back(header.second);
        }
    }
    return values;
}

QByteArray cookiePair(const QByteArray &setCookie)
{
    return setCookie.first(setCookie.indexOf(';'));
}

QByteArray cookieValue(const QVector<QByteArray> &setCookies,
                       QByteArrayView name)
{
    const QByteArray prefix = QByteArray(name.data(), name.size()) + '=';
    for (const QByteArray &header : setCookies) {
        const QByteArray pair = cookiePair(header);
        if (pair.startsWith(prefix))
            return pair.mid(prefix.size());
    }
    return {};
}

// QObject's weak pointer expires after member destruction, which proves the
// captured SecretValue has been destroyed even when Qt skips the continuation.
struct ObservedSecret final : QObject {
    app::SecretValue token{QByteArray(43,'A')};
};

transport::HttpResponse waitFor(QFuture<transport::HttpResponse> future)
{
    future.waitForFinished();
    return future.result();
}

class FakePublicationTasks final : public project::IPublicationTaskRepository
{
public:
    explicit FakePublicationTasks(std::shared_ptr<std::atomic<int>> reads,
                                  std::shared_ptr<std::atomic<int>> creations = {})
        : m_reads(std::move(reads)), m_creations(std::move(creations))
    {
        const auto now = QDateTime::currentDateTimeUtc();
        m_task.publicationId = QStringLiteral("publication-1");
        m_task.projectId = QStringLiteral("project-1");
        m_task.revisionId = QStringLiteral("revision-1");
        m_task.nodeId = QStringLiteral("node-1");
        m_task.initiatedBy = QStringLiteral("user-001");
        m_task.sourceRowVersion = 2;
        m_task.artifactRowVersion = 1;
        m_task.modelSha256 = QCryptographicHash::hash(
            QByteArrayLiteral("model"), QCryptographicHash::Sha256).toHex();
        m_task.status = project::PublicationTaskStatus::ActualUnknown;
        m_task.rowVersion = 4;
        m_task.createdAtUtc = now.addSecs(-60);
        m_task.updatedAtUtc = now;
    }

    persistence::DbResult<project::PublicationRecoverySummary>
    reconcileInterrupted() override
    { return persistence::DbResult<project::PublicationRecoverySummary>::success({}); }
    persistence::DbResult<QHash<QString, QString>> activeRevisions(
        const QSet<QString> &) override
    { return persistence::DbResult<QHash<QString, QString>>::success({}); }
    persistence::DbResult<project::PublicationTask> createPending(
        QStringView, const project::NodeRuntimeArtifact &, QStringView,
        QStringView, bool) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> createPendingFromStored(
        const project::PublicationTaskCreationRequest &request,
        QStringView initiatedBy) override
    {
        if (!m_creations)
            return persistence::DbResult<project::PublicationTask>::failure({});
        if (request.publicationId == QStringLiteral("publication-conflict"))
            return persistence::DbResult<project::PublicationTask>::failure(
                {persistence::DbErrorCode::Conflict, QStringLiteral("请核查原任务"),
                 QStringLiteral("PUBLICATION_UNSETTLED_TASK/publication-1"), false});
        ++*m_creations;
        if (request.projectId != m_task.projectId
            || request.revisionId != m_task.revisionId
            || request.nodeId != m_task.nodeId
            || request.sourceRowVersion != m_task.sourceRowVersion
            || request.artifactRowVersion != m_task.artifactRowVersion
            || initiatedBy != m_task.initiatedBy)
            return persistence::DbResult<project::PublicationTask>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        auto created = m_task;
        created.publicationId = request.publicationId;
        created.expectedActualRevision = request.expectedActualRevision;
        created.activationRequired = request.activationRequired;
        created.status = project::PublicationTaskStatus::PendingAuthorization;
        created.rowVersion = 1;
        m_created = created;
        return persistence::DbResult<project::PublicationTask>::success(created);
    }
    persistence::DbResult<project::PublicationSourceSummary> publicationSource(
        QStringView projectId, QStringView revisionId, QStringView nodeId) override
    {
        ++*m_reads;
        if (projectId != m_task.projectId || revisionId != m_task.revisionId
            || nodeId != m_task.nodeId)
            return persistence::DbResult<project::PublicationSourceSummary>::failure(
                {persistence::DbErrorCode::NotFound, {}, {}, false});
        const bool activationRequired = m_created && m_created->activationRequired;
        return persistence::DbResult<project::PublicationSourceSummary>::success(
            {m_task.projectId, m_task.revisionId, m_task.nodeId,
             m_task.sourceRowVersion, m_task.artifactRowVersion,
             activationRequired ? QString{} : QStringLiteral("revision-current"),
             activationRequired});
    }
    persistence::DbResult<std::optional<project::PublicationTask>> findCurrent(QStringView projectId) override
    {
        return find(projectId == m_task.projectId ? m_task.publicationId : QStringLiteral("missing"));
    }
    persistence::DbResult<std::optional<project::PublicationTask>> find(
        QStringView publicationId) override
    {
        ++*m_reads;
        if (m_created && publicationId == m_created->publicationId)
            return persistence::DbResult<std::optional<project::PublicationTask>>::success(
                m_created);
        if (publicationId == m_task.publicationId)
            return persistence::DbResult<std::optional<project::PublicationTask>>::success(
                std::optional<project::PublicationTask>{m_task});
        return persistence::DbResult<std::optional<project::PublicationTask>>::success(
            std::nullopt);
    }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSource(
        QStringView, project::PublicationTaskStatus) override
    { return persistence::DbResult<project::CurrentPublicationSource>::failure({}); }
    persistence::DbResult<project::PublicationTask> expire(
        QStringView, quint64) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> transition(
        QStringView, project::PublicationTaskStatus,
        project::PublicationTaskStatus, quint64) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> commitAppliedSingleNode(
        QStringView, quint64, quint64, QStringView) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }

private:
    std::shared_ptr<std::atomic<int>> m_reads;
    std::shared_ptr<std::atomic<int>> m_creations;
    project::PublicationTask m_task;
    std::optional<project::PublicationTask> m_created;
};

class FakeDraftArtifacts final : public project::IDraftArtifactOperations
{
public:
    FakeDraftArtifacts(std::shared_ptr<std::atomic<int>> reads,
                       std::shared_ptr<std::atomic<int>> writes,
                       std::shared_ptr<std::atomic<int>> creates,
                       std::shared_ptr<std::atomic<int>> channels)
        : m_reads(std::move(reads)), m_writes(std::move(writes)),
          m_creates(std::move(creates)), m_channels(std::move(channels)) {}

    persistence::DbResult<project::ProjectRevision> createDraft(
        const project::DraftCreateRequest &request) override
    {
        ++*m_creates;
        if (request.projectId != u"project-1" || request.revisionId != u"revision-new"
            || !request.expectedActiveRevisionId.isEmpty()
            || request.expectedProjectRowVersion != 3)
            return persistence::DbResult<project::ProjectRevision>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        project::ProjectRevision draft;
        draft.projectId = request.projectId;
        draft.revisionId = request.revisionId;
        draft.revisionNumber = 1;
        draft.rowVersion = 1;
        return persistence::DbResult<project::ProjectRevision>::success(
            std::move(draft));
    }

    persistence::DbResult<std::optional<project::ProjectRevision>> findDraft(
        QStringView projectId, QStringView revisionId) override
    {
        if (projectId != u"project-1" || revisionId != u"revision-new")
            return persistence::DbResult<std::optional<project::ProjectRevision>>::success(
                std::nullopt);
        project::ProjectRevision draft;
        draft.projectId = projectId.toString();
        draft.revisionId = revisionId.toString();
        draft.revisionNumber = 1;
        draft.rowVersion = 1;
        return persistence::DbResult<std::optional<project::ProjectRevision>>::success(
            std::move(draft));
    }

    persistence::DbResult<project::DraftRevisionPage> listDrafts(
        const project::DraftRevisionListRequest &request) override
    {
        ++*m_reads;
        using Result = persistence::DbResult<project::DraftRevisionPage>;
        if (request.beforeRevisionNumber == 1000)
            return Result::failure({persistence::DbErrorCode::NotFound, {}, {}, false});
        if (request.beforeRevisionNumber == 1001)
            return Result::failure({persistence::DbErrorCode::Conflict, {}, {}, false});
        if (request.beforeRevisionNumber == 1002)
            return Result::failure({persistence::DbErrorCode::Unavailable, {}, {}, true});
        project::DraftRevisionPage page;
        page.projectId = request.projectId;
        page.activeRevisionId = QStringLiteral("published-base");
        page.projectRowVersion = 9007199254740993ULL;
        for (const auto number : {quint64{10}, quint64{8}, quint64{3}}) {
            if (request.beforeRevisionNumber && number >= request.beforeRevisionNumber) continue;
            page.drafts.append({request.projectId, QStringLiteral("draft-%1").arg(number),
                page.activeRevisionId, number, 9007199254740995ULL,
                QStringLiteral("设备点表草稿"), QDateTime::currentDateTimeUtc()});
        }
        if (page.drafts.size() > request.limit) {
            page.drafts = page.drafts.mid(0, request.limit);
            page.nextBeforeRevisionNumber = page.drafts.last().revisionNumber;
        }
        if (request.beforeRevisionNumber == 1003)
            page.drafts.first().basedOnRevisionId = QStringLiteral("wrong-base");
        return Result::success(std::move(page));
    }

    persistence::DbResult<project::Channel> createChannel(
        const project::DraftChannelCreateRequest &request) override
    {
        ++*m_channels;
        if (request.channel.projectId != u"project-1"
            || request.channel.revisionId != u"revision-new"
            || request.channel.channelId != u"channel-new"
            || request.expectedRevisionRowVersion != 1)
            return persistence::DbResult<project::Channel>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        project::Channel channel = request.channel;
        channel.rowVersion = 1;
        return persistence::DbResult<project::Channel>::success(std::move(channel));
    }

    persistence::DbResult<project::Channel> updateChannel(
        const project::DraftChannelCreateRequest &request) override
    {
        if (request.expectedChannelRowVersion != 1 || request.expectedRevisionRowVersion != 1)
            return persistence::DbResult<project::Channel>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        auto channel = request.channel;
        channel.rowVersion = 2;
        return persistence::DbResult<project::Channel>::success(std::move(channel));
    }

    persistence::DbResult<quint64> deleteChannel(
        const project::DraftChannelDeleteRequest &request) override
    {
        ++*m_channels;
        using Result = persistence::DbResult<quint64>;
        if (request.channelId == u"referenced")
            return Result::failure({persistence::DbErrorCode::Conflict, {},
                QStringLiteral("CHANNEL_REFERENCED"), false});
        if (request.channelId == u"unknown")
            return Result::failure({persistence::DbErrorCode::CommitResultUnknown, {}, {}, false});
        if (request.channelId != u"channel-new")
            return Result::failure({persistence::DbErrorCode::NotFound, {}, {}, false});
        if (request.expectedRevisionRowVersion != 1 || request.expectedChannelRowVersion != 1)
            return Result::failure({persistence::DbErrorCode::Conflict, {}, {}, false});
        return Result::success(2);
    }

    persistence::DbResult<quint64> deletePoint(const project::DraftPointDeleteRequest &request, const std::function<bool()> &authorize) override
    {
        using Result=persistence::DbResult<quint64>;
        if(!authorize())return Result::failure({persistence::DbErrorCode::PermissionDenied,{}, {},false});
        if(request.pointId==u"referenced")return Result::failure({persistence::DbErrorCode::Conflict,QStringLiteral("点位仍被画面引用"),QStringLiteral("POINT_REFERENCED"),false});
        if(request.pointId==u"unknown")return Result::failure({persistence::DbErrorCode::CommitResultUnknown,{}, {},false});
        if(request.projectId!=u"project-1"||request.revisionId!=u"revision-new"||request.pointId!=u"point-new"||request.expectedRevisionRowVersion!=2||request.expectedPointRowVersion!=1)
            return Result::failure({persistence::DbErrorCode::Conflict,{}, {},false});
        return Result::success(3);
    }

    persistence::DbResult<project::DraftChannelPage> listChannels(
        const project::DraftChannelListRequest &request) override
    {
        project::DraftChannelPage page;
        page.revisionRowVersion = 1;
        const auto found = findChannel(request.projectId, request.revisionId, u"channel-new");
        if (found.value() && request.afterChannelId.isEmpty()) page.channels.append(*found.value());
        return persistence::DbResult<project::DraftChannelPage>::success(std::move(page));
    }

    persistence::DbResult<std::optional<project::Channel>> findChannel(
        QStringView projectId, QStringView revisionId,
        QStringView channelId) override
    {
        if (projectId != u"project-1" || revisionId != u"revision-new"
            || channelId != u"channel-new")
            return persistence::DbResult<std::optional<project::Channel>>::success(
                std::nullopt);
        project::Channel channel;
        channel.projectId = projectId.toString();
        channel.revisionId = revisionId.toString();
        channel.channelId = channelId.toString();
        channel.nodeId = QStringLiteral("node-1");
        channel.protocolId = QStringLiteral("iec104");
        channel.iec104Client = project::Iec104ClientSettings{
            QStringLiteral("127.0.0.1")};
        return persistence::DbResult<std::optional<project::Channel>>::success(
            std::move(channel));
    }

    persistence::DbResult<project::LogicalPoint> createPoint(
        const project::DraftPointCreateRequest &request) override
    {
        if (request.point.projectId != u"project-1"
            || request.point.revisionId != u"revision-new"
            || request.point.pointId != u"point-new"
            || request.expectedRevisionRowVersion != 2)
            return persistence::DbResult<project::LogicalPoint>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        project::LogicalPoint point = request.point;
        point.rowVersion = 1;
        return persistence::DbResult<project::LogicalPoint>::success(std::move(point));
    }

    persistence::DbResult<std::optional<project::LogicalPoint>> findPoint(
        QStringView projectId, QStringView revisionId,
        QStringView pointId) override
    {
        if (projectId != u"project-1" || revisionId != u"revision-new"
            || pointId != u"point-new")
            return persistence::DbResult<std::optional<project::LogicalPoint>>::success(
                std::nullopt);
        project::LogicalPoint point;
        point.projectId = projectId.toString();
        point.revisionId = revisionId.toString();
        point.pointId = pointId.toString();
        point.name = QStringLiteral("点位");
        point.unit = QStringLiteral("");
        point.iec104Inputs.append({QStringLiteral("binding-1"),
            QStringLiteral("channel-new"), 1, 1, false});
        return persistence::DbResult<std::optional<project::LogicalPoint>>::success(
            std::move(point));
    }

    persistence::DbResult<project::LogicalPoint> updatePoint(
        const project::DraftPointCreateRequest &request) override
    {
        using Result = persistence::DbResult<project::LogicalPoint>;
        if (request.point.pointId == u"missing")
            return Result::failure({persistence::DbErrorCode::NotFound, {}, {}, false});
        if (request.point.pointId == u"unknown")
            return Result::failure({persistence::DbErrorCode::CommitResultUnknown, {}, {}, false});
        const quint64 largeRevision = 9007199254740993ULL;
        const quint64 largePoint = 9007199254740995ULL;
        if ((request.expectedRevisionRowVersion != 2 || request.expectedPointRowVersion != 1)
            && (request.expectedRevisionRowVersion != largeRevision || request.expectedPointRowVersion != largePoint))
            return Result::failure({persistence::DbErrorCode::Conflict, {}, {}, false});
        auto point = request.point;
        // A distinguishable stored value verifies whether the HTTP parser
        // preserves omission separately from an explicit null clear.
        if (point.name == QStringLiteral("语义标志测试") && !request.stateSemanticsProvided)
            point.stateSemantics = project::SinglePointStateSemantics{QStringLiteral("旧零"), QStringLiteral("旧一")};
        point.rowVersion = request.expectedPointRowVersion + 1;
        return Result::success(std::move(point));
    }

    persistence::DbResult<project::DraftPointPage> listPoints(
        const project::DraftPointListRequest &request) override
    {
        using Result = persistence::DbResult<project::DraftPointPage>;
        if (request.revisionId == u"missing")
            return Result::failure({persistence::DbErrorCode::NotFound, {}, {}, false});
        if (request.revisionId == u"raced")
            return Result::failure({persistence::DbErrorCode::Conflict, {}, {}, false});
        project::DraftPointPage page;
        page.revisionRowVersion = 2;
        const auto point = findPoint(request.projectId, request.revisionId, u"point-new");
        if (point.value() && request.afterPointId.isEmpty()
            && (request.channelId.isEmpty() || request.channelId == u"channel-new")
            && (request.searchText.isEmpty() || point.value()->pointId.contains(request.searchText, Qt::CaseInsensitive)
                || point.value()->name.contains(request.searchText, Qt::CaseInsensitive)))
            page.points.append(*point.value());
        if (request.pageNumber) {
            page.pageNumber = 1;page.pageSize = request.limit;page.totalPages = 1;
            page.totalCount = quint64(page.points.size());
        }
        return Result::success(std::move(page));
    }

    persistence::DbResult<project::DraftArtifactVersions> versions(
        QStringView projectId, QStringView revisionId, QStringView nodeId) override
    {
        ++*m_reads;
        if (projectId != u"project-1" || revisionId != u"revision-1"
            || nodeId != u"node-1")
            return persistence::DbResult<project::DraftArtifactVersions>::failure(
                {persistence::DbErrorCode::NotFound, {}, {}, false});
        return persistence::DbResult<project::DraftArtifactVersions>::success(
            {QStringLiteral("project-1"), QStringLiteral("revision-1"),
             QStringLiteral("node-1"), 2, 0, false});
    }

    persistence::DbResult<project::NodeRuntimeArtifact> save(
        const project::DraftArtifactSaveRequest &request) override
    {
        ++*m_writes;
        if (request.nodeId == u"point-limit")
            return persistence::DbResult<project::NodeRuntimeArtifact>::failure({
                persistence::DbErrorCode::CapacityExceeded, {},
                QStringLiteral("MODEL_SOURCE_POINT_LIMIT"), false});
        if (request.nodeId == u"node-unsettled")
            return persistence::DbResult<project::NodeRuntimeArtifact>::failure({
                persistence::DbErrorCode::Conflict, QStringLiteral("未完成发布"),
                QStringLiteral("NODE_ARTIFACT_PUBLICATION_UNSETTLED/publication-1"), false});
        if (request.nodeId.startsWith(QStringLiteral("MODEL_")))
            return persistence::DbResult<project::NodeRuntimeArtifact>::failure({
                persistence::DbErrorCode::InvalidData,
                QStringLiteral("unsafe backend detail at /private/backend/source.cpp"),
                request.nodeId == u"MODEL_UNKNOWN"
                    ? QStringLiteral("MODEL_INPUT_CHANNEL_INVALID:/private/backend/source.cpp")
                    : request.nodeId, false});
        if (request.projectId != u"project-1"
            || request.revisionId != u"revision-1"
            || request.nodeId != u"node-1"
            || request.expectedRevisionRowVersion != 2
            || request.expectedArtifactRowVersion != 0)
            return persistence::DbResult<project::NodeRuntimeArtifact>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        project::NodeRuntimeArtifact artifact;
        artifact.projectId = request.projectId;
        artifact.revisionId = request.revisionId;
        artifact.nodeId = request.nodeId;
        artifact.sourceRowVersion = 2;
        artifact.rowVersion = 1;
        return persistence::DbResult<project::NodeRuntimeArtifact>::success(
            std::move(artifact));
    }

private:
    std::shared_ptr<std::atomic<int>> m_reads;
    std::shared_ptr<std::atomic<int>> m_writes;
    std::shared_ptr<std::atomic<int>> m_creates;
    std::shared_ptr<std::atomic<int>> m_channels;
};

}  // namespace

class TestAuthenticationHttpApi : public QObject
{
    Q_OBJECT

private slots:
    void businessSelectionIsAuthorizedDurableAndOneTime();
    void builtinAdministratorInitializesWithoutBootstrapFile();
    void webHostContextUsesCurrentScopedWorkspaces();
    void webBuildManifestRestrictsExactRoutesAndVerifiedAssets();
    void rejectsUntrustedOriginAndMalformedLogin();
    void completesCookieSessionAndCsrfProtectedLogout();
    void migratesAuthenticatedLegacySessionAcrossApiVersions();
    void rejectsDuplicateCookiesWithoutSelectingEitherPath();
    void capturedSessionSecretIsDestroyedWhenContinuationIsCanceledOrThrows();
    void userLookupRequiresSessionAndExactQuery();
    void publicationTaskRequiresCurrentProjectPublish();
    void publicationTaskCreationRequiresCsrfAndCurrentAuthorization();
    void draftArtifactRequiresEditAndCurrentVersions();
    void unboundPointCreationUsesRealHttpAndPreservesAuthorizationAndCas();
    void draftModelFailuresAreSafeAndActionable();
    void draftRevisionListIsReadOnlyAndScoped();
    void realtimePointRequiresExactScopeAndPreservesStaleTypedValue();
    void historyQueryRequiresCurrentPointScopeAndPreservesSamples();
    void eventHistoryRequiresCurrentScopeAndPreservesEventCursor();
    void historyTrendsAuthorizeEntirePointSetBeforeReading();
    void realtimeWebSocketChecksOriginAndRevokesSubscription();
};

void TestAuthenticationHttpApi::builtinAdministratorInitializesWithoutBootstrapFile()
{
#ifndef Q_OS_UNIX
    QSKIP("Unix-only deployment storage");
#else
    QTemporaryDir dir("/tmp/admin-business-http-XXXXXX"); QVERIFY(dir.isValid());
    auto file=[&](const QString &name,const QByteArray &data){QFile f(dir.path()+"/"+name);return f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(data)==data.size();};
    QVERIFY(file("state.lock",{}));
    QVERIFY(file("state.json",R"({"schemaVersion":1,"instanceId":"instance-1","business":"","version":"0","operations":[]})"));
    auto backend=state(); backend->user.userId="builtin-admin"; backend->loggedIn=true;
    identity::RoleBinding binding; binding.subjectId="builtin-admin"; binding.roleId="builtin-administrator";
    binding.projectId="default-project"; binding.scopeId="default-project"; binding.permissions={"deployment.manage"};
    backend->authorization.bindings={binding};
    const auto issued=identity::SessionTokenService{}.issue(backend->user,QDateTime::currentDateTimeUtc()); QVERIFY(issued); backend->issued=*issued;
    identity::BoundedAuthenticationWorker worker([backend](QString*){return std::make_unique<FakeIdentityBackend>(backend);}); QVERIFY(worker.start());
    app::BusinessSelectionHttpApi api(worker,{{"https://scada.example.com"}},dir.path(),"instance-1",std::make_shared<std::mutex>());
    auto post=request("POST","/api/v1/web/business"); post.headers["content-type"]="application/json";
    post.body=R"({"schemaVersion":"1","business":"forward","expectedVersion":"0","operationId":"admin-op"})";
    post.headers["cookie"]=QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName())+"="+issued->rawToken;
    QCOMPARE(waitFor(api.initialize(post)).status,403);
    post.headers["x-csrf-token"]=QString::fromLatin1(app::session_http::csrfToken(issued->rawToken.toLatin1()));
    QCOMPARE(waitFor(api.initialize(post)).status,200);
    QVERIFY(!QFile::exists(dir.path()+"/grants.json"));
    auto other=post; other.body.replace("forward","central"); QCOMPARE(waitFor(api.initialize(other)).status,409);
    backend->authorization.bindings.clear(); QCOMPARE(waitFor(api.initialize(post)).status,403);
    api.stop(); QVERIFY(worker.stop());
#endif
}

void TestAuthenticationHttpApi::businessSelectionIsAuthorizedDurableAndOneTime()
{
#ifndef Q_OS_UNIX
    QSKIP("Unix-only deployment storage");
#else
    QTemporaryDir dir("/tmp/business-http-XXXXXX");QVERIFY(dir.isValid());
    auto file=[&](const QString &name,const QByteArray &data){QFile f(dir.path()+"/"+name);return f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(data)==data.size();};
    QVERIFY(file("state.lock",{}));QVERIFY(file("state.json",R"({"schemaVersion":1,"instanceId":"instance-1","business":"","version":"0","operations":[]})"));
    auto backend=state();backend->loggedIn=true;const auto issued=identity::SessionTokenService{}.issue(backend->user,QDateTime::currentDateTimeUtc());QVERIFY(issued);backend->issued=*issued;
    identity::BoundedAuthenticationWorker worker([backend](QString*){return std::make_unique<FakeIdentityBackend>(backend);});QVERIFY(worker.start());
    const auto gate=std::make_shared<std::mutex>();
    std::atomic<int> activationRequests{0};
    app::BusinessSelectionHttpApi api(worker,{{"https://scada.example.com"}},dir.path(),"instance-1",gate,{},
        [&](const QString &business){if(business==u"forward")++activationRequests;});
    auto get=request("GET","/api/v1/web/business");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.read(get)).body).object().value("writable"),true);
    auto post=request("POST","/api/v1/web/business");post.headers["content-type"]="application/json";
    post.body=R"({"schemaVersion":"1","business":"forward","expectedVersion":"0","operationId":"op-1"})";
    QCOMPARE(waitFor(api.initialize(post)).status,401);
    post.headers["cookie"]=QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName())+"="+issued->rawToken;
    QCOMPARE(waitFor(api.initialize(post)).status,403);
    post.headers["x-csrf-token"]=QString::fromLatin1(app::session_http::csrfToken(issued->rawToken.toLatin1()));
    QCOMPARE(waitFor(api.initialize(post)).status,403); // Project administrator is not an instance grant.
    auto grant=QJsonObject{{"grantId","grant-1"},{"instanceId","instance-1"},{"subjectId",backend->user.userId},{"permission","deployment.manage"},{"authzVersion","7"},{"validFrom",QDateTime::currentDateTimeUtc().addSecs(-60).toString(Qt::ISODateWithMs)},{"validUntil",QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODateWithMs)},{"enabled",true}};
    auto grants=[&]{return QJsonDocument(QJsonObject{{"schemaVersion",1},{"instanceId","instance-1"},{"grants",QJsonArray{grant}}}).toJson();};
    QVERIFY(file("grants.json",grants()));
    auto bad=post;bad.headers["origin"]="https://attacker.example";QCOMPARE(waitFor(api.initialize(bad)).status,403);
    bad=post;bad.body.replace("\"0\"","\"1\"");QCOMPARE(waitFor(api.initialize(bad)).status,400);
    {std::lock_guard<std::mutex> held(*gate);QCOMPARE(waitFor(api.initialize(post)).status,503);}
    const auto selected=waitFor(api.initialize(post));QCOMPARE(selected.status,200);QCOMPARE(QJsonDocument::fromJson(selected.body).object().value("state"),"fixed");
    QVERIFY(!selected.body.contains("grant-1"));QVERIFY(!selected.body.contains(issued->rawToken.toLatin1()));
    QCOMPARE(QJsonDocument::fromJson(selected.body).object().value("runtimeReady"),false);
    QVERIFY(activationRequests.load()>0);
    QCOMPARE(waitFor(api.initialize(post)).status,200); // Idempotent original request only.
    bad=post;bad.body.replace("forward","auxiliary");QCOMPARE(waitFor(api.initialize(bad)).status,409);
    bad=post;bad.body.replace("op-1","op-2");QCOMPARE(waitFor(api.initialize(bad)).status,409);
    bool configured=false,guardUnavailable=false;
    app::BusinessSelectionHttpApi restarted(worker,{{"https://scada.example.com"}},dir.path(),"instance-1",gate,"forward",{},
        [&](const std::function<void()> &action)->persistence::DbResult<bool>{
            if(guardUnavailable)return persistence::DbResult<bool>::failure({persistence::DbErrorCode::Unavailable,"unavailable","TEST",true});
            if(configured)return persistence::DbResult<bool>::success(false);
            action();return persistence::DbResult<bool>::success(true);
        });
    QCOMPARE(restarted.fixedBusiness(),QString("forward"));
    const auto restored=QJsonDocument::fromJson(waitFor(restarted.read(get)).body).object();QCOMPARE(restored.value("business"),"forward");QCOMPARE(restored.value("writable"),false);QCOMPARE(restored.value("runtimeReady"),true);
    auto lookup=post;lookup.method="GET";lookup.path+="/operation";lookup.query="operationId=op-1";lookup.body.clear();QCOMPARE(waitFor(api.operation(lookup)).status,200);
    auto change=post;change.path+="/reselect";
    change.body=R"({"schemaVersion":"1","business":"auxiliary","expectedVersion":"1","operationId":"op-2"})";
    auto invalid=change;invalid.headers.remove("cookie");QCOMPARE(waitFor(restarted.reselect(invalid)).status,401);
    invalid=change;invalid.headers.remove("x-csrf-token");QCOMPARE(waitFor(restarted.reselect(invalid)).status,403);
    invalid=change;invalid.headers["origin"]="https://attacker.example";QCOMPARE(waitFor(restarted.reselect(invalid)).status,403);
    for(const auto &version:QList<QByteArray>{"0","01","-1","18446744073709551615","18446744073709551616"}){
        invalid=change;invalid.body.replace("\"expectedVersion\":\"1\"","\"expectedVersion\":\""+version+"\"");
        QCOMPARE(waitFor(restarted.reselect(invalid)).status,400);
    }
    configured=true;const auto denied=waitFor(restarted.reselect(change));QCOMPARE(denied.status,409);QVERIFY(denied.body.contains("WEB_BUSINESS_CONFIGURED"));
    QCOMPARE(restarted.fixedBusiness(),QString("forward"));
    configured=false;guardUnavailable=true;QCOMPARE(waitFor(restarted.reselect(change)).status,503);
    guardUnavailable=false;
    grant["enabled"]=false;QVERIFY(file("grants.json",grants()));QCOMPARE(waitFor(restarted.reselect(change)).status,403);
    grant["enabled"]=true;QVERIFY(file("grants.json",grants()));
    const auto changed=waitFor(restarted.reselect(change));QCOMPARE(changed.status,200);
    const auto receipt=QJsonDocument::fromJson(changed.body).object();
    QCOMPARE(receipt.value("business"),"auxiliary");QCOMPARE(receipt.value("version"),"2");
    QCOMPARE(receipt.value("operationBusiness"),"auxiliary");QCOMPARE(receipt.value("operationVersion"),"2");
    QCOMPARE(receipt.value("runtimeReady"),false);
    QCOMPARE(waitFor(restarted.reselect(change)).status,200); // Original retry does not create a second operation.
    invalid=change;invalid.body.replace("op-2","op-3");QCOMPARE(waitFor(restarted.reselect(invalid)).status,409);
    invalid.body.replace("\"expectedVersion\":\"1\"","\"expectedVersion\":\"2\"");
    const auto switching=waitFor(restarted.reselect(invalid));QCOMPARE(switching.status,409);QVERIFY(switching.body.contains("WEB_BUSINESS_SWITCHING"));
    const auto oldReceipt=QJsonDocument::fromJson(waitFor(restarted.operation(lookup)).body).object();
    QCOMPARE(oldReceipt.value("business"),"auxiliary");QCOMPARE(oldReceipt.value("operationBusiness"),"forward");QCOMPARE(oldReceipt.value("operationVersion"),"1");
    grant["enabled"]=false;QVERIFY(file("grants.json",grants()));QCOMPARE(waitFor(api.operation(lookup)).status,403);QCOMPARE(waitFor(api.initialize(post)).status,403);
    QVERIFY(file("state.json","{"));QCOMPARE(waitFor(api.read(get)).status,503);QCOMPARE(api.fixedBusiness(),QString("unavailable"));
    api.stop();restarted.stop();QVERIFY(worker.stop());
#endif
}

void TestAuthenticationHttpApi::unboundPointCreationUsesRealHttpAndPreservesAuthorizationAndCas()
{
    const auto backendState=state();backendState->loggedIn=true;
    const auto issued=identity::SessionTokenService{}.issue(backendState->user,QDateTime::currentDateTimeUtc());QVERIFY(issued);backendState->issued=*issued;
    identity::RoleBinding binding;binding.subjectId=backendState->user.userId;binding.roleId="point-editor";binding.projectId="project-1";binding.scopeType=identity::ScopeType::Project;binding.scopeId="project-1";binding.permissions={"point.edit"};backendState->authorization.bindings={binding};
    identity::BoundedAuthenticationWorker identities([backendState](QString*)->std::unique_ptr<identity::IIdentityBackend>{return std::make_unique<FakeIdentityBackend>(backendState);});QVERIFY(identities.start());
    auto count=std::make_shared<std::atomic<int>>(0);project::BoundedDraftArtifactWorker drafts([count](QString*)->std::unique_ptr<project::IDraftArtifactOperations>{return std::make_unique<FakeDraftArtifacts>(count,count,count,count);});QVERIFY(drafts.start());
    app::AuthenticationHttpPolicy policy;policy.allowedOrigins={"https://scada.example.com"};app::ProjectHttpApi api(identities,policy,nullptr,{},&drafts);app::AuthenticationHttpApi authentication(identities,policy);
    const auto cookieValue=QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()+'='+issued->rawToken.toLatin1());auto me=request("GET","/api/v1/auth/me");me.headers["cookie"]=cookieValue;
    const auto session=waitFor(authentication.currentSession(me));QCOMPARE(session.status,200);const auto csrf=QJsonDocument::fromJson(session.body).object()["csrfToken"].toString();QVERIFY(!csrf.isEmpty());
    transport::QtHttpTransport transport;transport.addAsyncRoute("POST","/api/v1/draft-points",[&api](const auto &request){return api.createDraftPoint(request);});QString error;QVERIFY2(transport.listen("127.0.0.1",0,&error),qPrintable(error));
    QNetworkAccessManager manager;const auto url=QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/draft-points").arg(transport.boundPort()));
    const auto post=[&](const QJsonObject &body,const QByteArray &token=QByteArray("valid"),const QByteArray &origin=QByteArray("https://scada.example.com")){
        QNetworkRequest network(url);network.setHeader(QNetworkRequest::ContentTypeHeader,QStringLiteral("application/json"));network.setRawHeader("Cookie",cookieValue.toLatin1());network.setRawHeader("Origin",origin);if(!token.isEmpty())network.setRawHeader("X-CSRF-Token",token=="valid"?csrf.toLatin1():token);
        auto *reply=manager.post(network,QJsonDocument(body).toJson(QJsonDocument::Compact));QEventLoop loop;QTimer timer;timer.setSingleShot(true);QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);QObject::connect(&timer,&QTimer::timeout,&loop,&QEventLoop::quit);timer.start(5000);loop.exec();if(!reply->isFinished())reply->abort();
        const auto result=QPair<int,QJsonObject>{reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),QJsonDocument::fromJson(reply->readAll()).object()};delete reply;return result;
    };
    const QJsonObject original{{"schemaVersion","1"},{"projectId","project-1"},{"revisionId","revision-new"},{"pointId","point-new"},{"type","single_point"},{"name","未绑定计算候选"},{"unit",""},{"expectedRevisionRowVersion","2"},{"iec104Inputs",QJsonArray{}},{"historyPolicy",QJsonValue::Null},{"sourceKind","unbound"}};
    const auto created=post(original);QCOMPARE(created.first,201);QCOMPARE(created.second["pointId"],QJsonValue("point-new"));QVERIFY(created.second["iec104Inputs"].toArray().isEmpty());QVERIFY(!created.second.contains("inputProtocol"));QVERIFY(!created.second.contains("sourceKind"));
    auto body=original;body["type"]="analog";body["unit"]="kV";body["historyPolicy"]=QJsonObject{{"schemaVersion",1},{"onValueChange",true},{"onQualityChange",true},{"periodicMillis",1000},{"maximumGapMillis",QJsonValue::Null},{"floatDeadband",0.5},{"inputSource","realtime"}};const auto withHistory=post(body);QCOMPARE(withHistory.first,201);QCOMPARE(withHistory.second["historyPolicy"],body["historyPolicy"]);
    for(const auto &kind:{QStringLiteral("calculated"),QStringLiteral("acquired"),QStringLiteral("other")}){body=original;body["sourceKind"]=kind;QCOMPARE(post(body).first,400);}
    body=original;body["inputProtocol"]="iec61850";QCOMPARE(post(body).first,400);
    body=original;body["iec104Inputs"]=QJsonArray{QJsonObject{{"bindingId","binding"},{"channelId","channel"},{"ioa",1},{"typeId",1},{"enabled",true}}};QCOMPARE(post(body).first,400);
    for(const auto &type:{QStringLiteral("double_point"),QStringLiteral("counter"),QStringLiteral("text")}){body=original;body["type"]=type;QCOMPARE(post(body).first,400);}
    body=original;body.remove("sourceKind");QCOMPARE(post(body).first,400);body["inputProtocol"]="iec61850";QCOMPARE(post(body).first,201);
    body=original;body["expectedRevisionRowVersion"]="1";QCOMPARE(post(body).first,409);QCOMPARE(post(original,{}).first,403);QCOMPARE(post(original,"valid","https://untrusted.example").first,403);
    body=original;body["projectId"]="other-project";QCOMPARE(post(body).first,403);backendState->authorization.bindings.clear();QCOMPARE(post(original).first,403);
    transport.stop();QVERIFY(drafts.stop());QVERIFY(identities.stop());
}

void TestAuthenticationHttpApi::webHostContextUsesCurrentScopedWorkspaces()
{
    const auto backendState = state();
    const auto issued = identity::SessionTokenService{}.issue(backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued); backendState->issued = *issued; backendState->loggedIn = true;
    identity::WorkspaceDefinition engineering{QStringLiteral("engineering"), QStringLiteral("工程配置"),
        QStringLiteral("workspace.engineering.enter"), QStringLiteral("/engineering"), QStringLiteral("gear"), 20, true};
    backendState->workspaceAccess.availableWorkspaces.append(engineering);
    identity::RoleBinding first;
    first.subjectId = backendState->user.userId; first.roleId = "operator"; first.projectId = "project-a";
    first.scopeType = identity::ScopeType::Point; first.scopeId = "point-a";
    first.permissions = {"workspace.ops.enter", "point.read"};
    auto second = first; second.projectId = "project-b"; second.permissions = {"workspace.engineering.enter", "project.edit"};
    backendState->authorization.bindings = {first, second};
    identity::BoundedAuthenticationWorker worker([backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
        return std::make_unique<FakeIdentityBackend>(backendState);
    });
    QVERIFY(worker.start());
    app::AuthenticationHttpPolicy policy;
    app::AuthenticationHttpApi api(worker, policy);
    auto hostRequest = request("GET", "/api/v1/web/host");
    auto host = app::AuthenticationHttpApi::webHost(hostRequest);
    QCOMPARE(host.status, 200);
    QCOMPARE(QJsonDocument::fromJson(host.body).object().value("hostKind").toString(), QString("scada"));
    QVERIFY(!host.body.contains("project-a"));
    auto businessRequest = request("GET", "/api/v1/web/business");
    auto business = app::AuthenticationHttpApi::webBusiness(businessRequest, QStringView{});
    QCOMPARE(business.status, 200);
    auto businessObject = QJsonDocument::fromJson(business.body).object();
    QCOMPARE(businessObject.value("state").toString(), QString("unconfigured"));
    QVERIFY(businessObject.value("business").isNull());
    QCOMPARE(businessObject.value("writable").toBool(), false);
    business = app::AuthenticationHttpApi::webBusiness(businessRequest, u"auxiliary");
    businessObject = QJsonDocument::fromJson(business.body).object();
    QCOMPARE(businessObject.value("state").toString(), QString("fixed"));
    QCOMPARE(businessObject.value("business").toString(), QString("auxiliary"));
    businessRequest.query = "business=forward";
    QCOMPARE(app::AuthenticationHttpApi::webBusiness(businessRequest, u"auxiliary").status, 400);
    businessRequest.query.clear();
    QCOMPARE(app::AuthenticationHttpApi::webBusiness(businessRequest, u"invalid").status, 503);
    auto query = request("GET", "/api/v1/web/context");
    QCOMPARE(waitFor(api.webContext(query)).status, 401);
    query.headers.insert("cookie", QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()) + '=' + issued->rawToken);
    auto global = waitFor(api.webContext(query));
    QCOMPARE(global.status, 200);
    QCOMPARE(QJsonDocument::fromJson(global.body).object().value("workspaces").toArray().size(), 2);
    QVERIFY(!QJsonDocument::fromJson(global.body).object().contains("patrolUdpSimulation"));
    app::AuthenticationHttpApi limited(worker,policy,app::TrustedRequestSource{}, {},{},9300,false,{},QSet<QString>{"points","identity"});
    const auto limitedContext=QJsonDocument::fromJson(waitFor(limited.webContext(query)).body).object();
    QCOMPARE(limitedContext["workspaces"].toArray().size(),2);
    QCOMPARE(limitedContext["modules"].toArray(),QJsonArray({"identity","points"}));
    app::AuthenticationHttpApi simulationApi(worker, policy, app::TrustedRequestSource{}, "project-b", "node-1");
    auto simulationResponse=waitFor(simulationApi.webContext(query));
    auto simulation=QJsonDocument::fromJson(simulationResponse.body).object().value("patrolUdpSimulation").toObject();
    QCOMPARE(simulation.value("projectId").toString(),QString("project-b"));
    QCOMPARE(simulation.value("nodeId").toString(),QString("node-1"));
    QCOMPARE(simulation.value("remoteAddress").toString(),QString("127.0.0.1"));
    QCOMPARE(simulation.value("remotePort").toInt(),9300);
    QVERIFY(!simulation.contains("simulatedInputDeclared"));
    app::AuthenticationHttpApi declaredSimulationApi(worker, policy, app::TrustedRequestSource{}, "project-b", "node-1", 9300, true);
    auto declaredSimulation=QJsonDocument::fromJson(waitFor(declaredSimulationApi.webContext(query)).body).object().value("patrolUdpSimulation").toObject();
    QVERIFY(declaredSimulation.value("simulatedInputDeclared").isBool());
    QVERIFY(declaredSimulation.value("simulatedInputDeclared").toBool());
    query.query = "projectId=project-a";
    auto scoped = waitFor(api.webContext(query));
    QCOMPARE(scoped.status, 200);
    const auto object = QJsonDocument::fromJson(scoped.body).object();
    QCOMPARE(object.value("authzVersion").toString(), QString("7"));
    QCOMPARE(object.value("workspaces").toArray().size(), 1);
    QCOMPARE(object.value("workspaces").toArray().first().toObject().value("id").toString(), QString("ops"));
    QVERIFY(!object.value("modules").toArray().contains("acquisition"));
    QVERIFY(!QJsonDocument::fromJson(waitFor(simulationApi.webContext(query)).body).object().contains("patrolUdpSimulation"));
    QVERIFY(!QJsonDocument::fromJson(waitFor(declaredSimulationApi.webContext(query)).body).object().contains("patrolUdpSimulation"));
    app::AuthenticationHttpApi wrongScopeApi(worker, policy, app::TrustedRequestSource{}, "project-a", "node-1");
    query.query.clear();
    QVERIFY(!QJsonDocument::fromJson(waitFor(wrongScopeApi.webContext(query)).body).object().contains("patrolUdpSimulation"));
    QVERIFY(!scoped.body.contains(issued->rawToken.toLatin1()));
    query.query = "projectId=not-authorized";
    QCOMPARE(waitFor(api.webContext(query)).status, 403);
    query.query = "projectId=project-a&projectId=project-b";
    QCOMPARE(waitFor(api.webContext(query)).status, 400);
    query.query = "hostKind=forwardLocal";
    QCOMPARE(waitFor(api.webContext(query)).status, 400);
    query.query = "projectId=project-a";
    backendState->authorization.bindings.clear();
    QCOMPARE(waitFor(api.webContext(query)).status, 403);
    query.query.clear(); backendState->workspaceAccess.availableWorkspaces.clear();
    auto empty = waitFor(api.webContext(query));
    QCOMPARE(empty.status, 200);
    QVERIFY(QJsonDocument::fromJson(empty.body).object().value("workspaces").toArray().isEmpty());
    QVERIFY(QJsonDocument::fromJson(empty.body).object().value("modules").toArray().isEmpty());
    backendState->loggedIn = false;
    QCOMPARE(waitFor(api.webContext(query)).status, 401);
}

void TestAuthenticationHttpApi::webBuildManifestRestrictsExactRoutesAndVerifiedAssets()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QFile index(temporary.path() + "/index.html");
    QVERIFY(index.open(QIODevice::WriteOnly)); index.write("<!doctype html><title>verified</title>"); index.close();
    QVERIFY(index.open(QIODevice::ReadOnly)); const auto bytes = index.readAll(); index.close();
    QJsonObject object{{"schemaVersion", "1"}, {"webContractVersion", "1"}, {"hostKind", "forwardLocal"},
        {"modules", QJsonArray{"acquisition", "points"}}, {"documentRoutes", QJsonArray{"/", "/configuration"}},
        {"assets", QJsonArray{QJsonObject{{"url", "/index.html"}, {"mimeType", "text/html; charset=utf-8"},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}}}}};
    const auto writeManifest = [&] {
        QFile file(temporary.path() + "/web-build.json");
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        return file.write(QJsonDocument(object).toJson()) > 0;
    };
    QVERIFY(writeManifest());
    PowerComm::WebDelivery::WebBuildManifest build;
    QString error;
    QVERIFY(build.load(temporary.path(), "forwardLocal", &error));
    QVERIFY(build.find("/")); QVERIFY(build.find("/configuration"));
    for (const auto &url : {"/unknown", "/ops", "/api/v1/missing", "/../index.html", "/%2e%2e/index.html", "/assets/missing.js"})
        QVERIFY(!build.find(url));
    QVERIFY(!build.load(temporary.path(), "scada", &error));
    object["documentRoutes"] = QJsonArray{"/", "/api/v1/health"};
    QVERIFY(writeManifest()); QVERIFY(!build.load(temporary.path(), "forwardLocal", &error));
    object["documentRoutes"] = QJsonArray{"/", "/ops"};
    QVERIFY(writeManifest()); QVERIFY(!build.load(temporary.path(), "forwardLocal", &error));
    object["documentRoutes"] = QJsonArray{"/"};
    QVERIFY(writeManifest());
    QVERIFY(index.open(QIODevice::WriteOnly | QIODevice::Append)); index.write("tampered"); index.close();
    QVERIFY(!build.load(temporary.path(), "forwardLocal", &error));
    QVERIFY(!build.find("/"));
}

void TestAuthenticationHttpApi::realtimeWebSocketChecksOriginAndRevokesSubscription()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued.has_value());
    backendState->issued = *issued;
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("operator");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Point;
    binding.scopeId = QStringLiteral("point-1");
    binding.permissions.insert(QStringLiteral("point.read"));
    backendState->authorization.bindings.append(binding);
    auto snapshot = std::make_shared<realtime::PointPartitionSnapshot>();
    snapshot->identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                          QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                          QStringLiteral("stream-1")};
    snapshot->sessionEpoch = 4;
    snapshot->nextSequence = 12;
    realtime::PointState point;
    point.pointId = QStringLiteral("point-1");
    point.bindingId = QStringLiteral("binding-1");
    point.channelId = QStringLiteral("channel-1");
    point.value = false;
    point.receivedTime = {100, 0};
    snapshot->points.insert(point.pointId, point);
    bool installed = false;
    app::ForwardIngress ingress;
    app::RealtimePointHttpApi http(worker,
        [snapshot, &installed](QStringView nodeId, QStringView projectId)
            -> std::shared_ptr<const realtime::PointPartitionSnapshot> {
            return installed && nodeId == QStringView{u"node-1"}
                    && projectId == QStringView{u"project-1"} ? snapshot : nullptr;
        });
    app::RealtimePointWebSocketApi subscriptions(http, ingress);
    transport::QtHttpTransport transport;
    transport.addWebSocketRoute(
        QStringLiteral("/api/v1/realtime/points/subscribe"),
        [](const transport::HttpRequest &request) {
            return request.headers.value(QStringLiteral("origin"))
                == QStringLiteral("https://scada.example.com");
        },
        [&subscriptions](const transport::HttpRequest &request,
                         transport::IWebSocketPeer *peer) {
            subscriptions.accept(request, peer);
        });
    QString error;
    QVERIFY2(transport.listen(QStringLiteral("127.0.0.1"), 0, &error),
             qPrintable(error));
    const QUrl url(QStringLiteral(
        "ws://127.0.0.1:%1/api/v1/realtime/points/subscribe?projectId=project-1&nodeId=node-1&pointId=point-1")
        .arg(transport.boundPort()));
    QNetworkRequest request(url);
    request.setRawHeader("Cookie", app::AuthenticationHttpApi::sessionCookieName()
                                + '=' + issued->rawToken.toLatin1());
    QWebSocket rejected(QStringLiteral("https://evil.example.com"));
    QSignalSpy rejectedConnected(&rejected, &QWebSocket::connected);
    QSignalSpy rejectedError(&rejected, &QWebSocket::errorOccurred);
    rejected.open(request);
    QTRY_VERIFY_WITH_TIMEOUT(rejectedError.size() >= 1, 3000);
    QCOMPARE(rejected.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(rejectedConnected.size(), 0);
    QWebSocket unauthenticated(QStringLiteral("https://scada.example.com"));
    QSignalSpy unauthenticatedClosed(&unauthenticated, &QWebSocket::disconnected);
    QSignalSpy unauthenticatedError(&unauthenticated, &QWebSocket::errorOccurred);
    QSignalSpy unauthenticatedMessages(&unauthenticated,
                                       &QWebSocket::textMessageReceived);
    unauthenticated.open(url);
    QTRY_VERIFY_WITH_TIMEOUT(!unauthenticatedClosed.isEmpty() || !unauthenticatedError.isEmpty(), 3000);
    QCOMPARE(unauthenticated.state(), QAbstractSocket::UnconnectedState);
    QCOMPARE(unauthenticatedMessages.size(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(subscriptions.activeSubscriptions() == 0, 3000);
    QWebSocket client(QStringLiteral("https://scada.example.com"));
    QSignalSpy connected(&client, &QWebSocket::connected);
    QSignalSpy messages(&client, &QWebSocket::textMessageReceived);
    QSignalSpy disconnected(&client, &QWebSocket::disconnected);
    client.open(request);
    QTRY_VERIFY_WITH_TIMEOUT(connected.size() == 1, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(messages.size() == 1, 3000);
    QCOMPARE(subscriptions.activeSubscriptions(), 1);
    auto first = QJsonDocument::fromJson(messages.at(0).at(0).toString().toUtf8()).object();
    QCOMPARE(first.value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PointUnavailable")));
    installed = true;
    ingress.pointStateChanged(QStringLiteral("node-1"), QStringLiteral("project-1"));
    QTRY_VERIFY_WITH_TIMEOUT(messages.size() == 2, 3000);
    auto current = QJsonDocument::fromJson(messages.at(1).at(0).toString().toUtf8()).object();
    QCOMPARE(current.value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PointState")));
    QCOMPARE(current.value(QStringLiteral("state")).toObject()
                 .value(QStringLiteral("nextSequence")),
             QJsonValue(QStringLiteral("12")));
    snapshot->nextSequence = 13;
    snapshot->points[QStringLiteral("point-1")].value = true;
    ingress.pointStateChanged(QStringLiteral("node-1"), QStringLiteral("project-1"));
    QTRY_VERIFY_WITH_TIMEOUT(messages.size() == 3, 3000);
    auto second = QJsonDocument::fromJson(messages.at(2).at(0).toString().toUtf8()).object();
    QCOMPARE(second.value(QStringLiteral("state")).toObject()
                 .value(QStringLiteral("nextSequence")),
             QJsonValue(QStringLiteral("13")));
    backendState->authorization.bindings.clear();
    ingress.pointStateChanged(QStringLiteral("node-1"), QStringLiteral("project-1"));
    QTRY_VERIFY_WITH_TIMEOUT(disconnected.size() == 1, 3000);
    QCOMPARE(messages.size(), 3);
    QTRY_VERIFY_WITH_TIMEOUT(subscriptions.activeSubscriptions() == 0, 3000);
    backendState->authorization.bindings.append(binding);
    FakeWebSocketPeer slow;
    slow.backlog = app::RealtimePointWebSocketApi::MaximumQueuedBytes + 1;
    transport::HttpRequest subscriptionRequest;
    subscriptionRequest.method = QStringLiteral("GET");
    subscriptionRequest.path = QStringLiteral("/api/v1/realtime/points/subscribe");
    subscriptionRequest.query = QStringLiteral(
        "projectId=project-1&nodeId=node-1&pointId=point-1");
    subscriptionRequest.headers.insert(QStringLiteral("cookie"),
        QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()
                            + '=' + issued->rawToken.toLatin1()));
    subscriptions.accept(subscriptionRequest, &slow);
    QTRY_VERIFY_WITH_TIMEOUT(slow.sent.size() == 1, 3000);
    QCOMPARE(subscriptions.resyncCount(), quint64{1});
    QCOMPARE(slow.sent.size(), 1);
    QCOMPARE(QJsonDocument::fromJson(slow.sent.first()).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ResyncRequired")));
    QTRY_VERIFY_WITH_TIMEOUT(slow.closed, 2000);
    QCOMPARE(subscriptions.activeSubscriptions(), 0);
    transport.stop();
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::realtimePointRequiresExactScopeAndPreservesStaleTypedValue()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued.has_value());
    backendState->issued = *issued;
    auto snapshot = std::make_shared<realtime::PointPartitionSnapshot>();
    snapshot->identity.projectId = QStringLiteral("project-1");
    snapshot->identity.nodeId = QStringLiteral("node-1");
    snapshot->identity.instanceId = QStringLiteral("instance-1");
    snapshot->identity.configRevision = QStringLiteral("revision-1");
    snapshot->identity.streamId = QStringLiteral("stream-1");
    snapshot->sessionEpoch = 7;
    snapshot->nextSequence = 9007199254740993ULL;
    snapshot->availability = realtime::PartitionAvailability::Stale;
    realtime::PointState point;
    point.pointId = QStringLiteral("point-1");
    point.bindingId = QStringLiteral("binding-1");
    point.channelId = QStringLiteral("channel-1");
    point.sourceGeneration = 9007199254740993ULL;
    point.value = quint64{9007199254740993ULL};
    point.quality.validity = realtime::Validity::Good;
    point.quality.freshness = realtime::Freshness::Fresh;
    point.sourceTime = realtime::SourceInstant{{123, 456000000},
        realtime::TimePrecision::Millisecond, false};
    point.receivedTime = {124, 0};
    snapshot->points.insert(point.pointId, point);
    int reads = 0;
    bool readOnOwningThread = false;
    app::RealtimePointHttpApi api(worker,
        [&](QStringView nodeId, QStringView projectId)
            -> std::shared_ptr<const realtime::PointPartitionSnapshot> {
            readOnOwningThread = QThread::currentThread() == api.thread();
            ++reads;
            return nodeId == QStringView{u"node-1"}
                    && projectId == QStringView{u"project-1"} ? snapshot : nullptr;
        });
    auto query = request(QStringLiteral("GET"),
                         QStringLiteral("/api/v1/realtime/points/latest"));
    query.query = QStringLiteral("projectId=project-1&nodeId=node-1&pointId=point-1");
    query.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName() + '='
        + issued->rawToken.toLatin1()));
    const auto await = [](QFuture<transport::HttpResponse> future) {
        QFutureWatcher<transport::HttpResponse> watcher;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&watcher, &QFutureWatcherBase::finished,
                         &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        watcher.setFuture(future);
        timeout.start(5000);
        if (!watcher.isFinished()) loop.exec();
        return watcher.isFinished() ? watcher.result() : transport::HttpResponse{503};
    };
    QCOMPARE(await(api.latestPoint(query)).status, 403);
    QCOMPARE(reads, 0);
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("operator");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Point;
    binding.scopeId = QStringLiteral("point-2");
    binding.permissions.insert(QStringLiteral("point.read"));
    backendState->authorization.bindings.append(binding);
    QCOMPARE(await(api.latestPoint(query)).status, 403);
    QCOMPARE(reads, 0);
    backendState->authorization.bindings.last().scopeId = QStringLiteral("point-1");
    const auto allowed = await(api.latestPoint(query));
    QCOMPARE(allowed.status, 200);
    QCOMPARE(reads, 1);
    QVERIFY(readOnOwningThread);
    const auto payload = QJsonDocument::fromJson(allowed.body).object();
    QCOMPARE(payload.value(QStringLiteral("availability")).toString(),
             QStringLiteral("stale"));
    QCOMPARE(payload.value(QStringLiteral("nextSequence")).toString(),
             QStringLiteral("9007199254740993"));
    const auto output = payload.value(QStringLiteral("point")).toObject();
    QCOMPARE(output.value(QStringLiteral("sourceGeneration")).toString(),
             QStringLiteral("9007199254740993"));
    QCOMPARE(output.value(QStringLiteral("value")).toObject()
                 .value(QStringLiteral("value")).toString(),
             QStringLiteral("9007199254740993"));
    QCOMPARE(output.value(QStringLiteral("sourceTime")).toObject()
                 .value(QStringLiteral("trust")).toString(),
             QStringLiteral("untrusted"));
    QVERIFY(!allowed.body.contains(issued->rawToken.toLatin1()));
    backendState->authorization.authzVersion = 8;
    QCOMPARE(await(api.latestPoint(query)).status, 403);
    QCOMPARE(reads, 1);
    backendState->authorization.authzVersion = 7;
    auto wrongNode = query;
    wrongNode.query = QStringLiteral("projectId=project-1&nodeId=node-2&pointId=point-1");
    QCOMPARE(await(api.latestPoint(wrongNode)).status, 404);
    QCOMPARE(reads, 2);
    auto duplicateCookie = query;
    duplicateCookie.headers.insert(QStringLiteral("cookie"),
        query.headers.value(QStringLiteral("cookie")) + QStringLiteral("; ")
            + query.headers.value(QStringLiteral("cookie")));
    QCOMPARE(await(api.latestPoint(duplicateCookie)).status, 401);
    QCOMPARE(reads, 2);
    query.query += QStringLiteral("&pointId=point-2");
    QCOMPARE(await(api.latestPoint(query)).status, 400);
    QCOMPARE(reads, 2);
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::rejectsUntrustedOriginAndMalformedLogin()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    QVector<identity::audit::AuditEvent> events;
    app::AuthenticationHttpApi api(worker,policy,app::TrustedRequestSource{}, {},{},9300,false,
        [&](identity::audit::AuditEvent event){events.push_back(std::move(event));return true;});

    auto untrusted = request(QStringLiteral("POST"),
                             QStringLiteral("/api/v1/auth/login"));
    untrusted.requestId="origin-request";untrusted.peerAddress="192.0.2.4";
    untrusted.headers.remove(QStringLiteral("origin"));
    QCOMPARE(waitFor(api.login(untrusted)).status, 403);

    auto malformed = request(QStringLiteral("POST"),
                             QStringLiteral("/api/v1/auth/login"));
    malformed.headers.insert(QStringLiteral("content-type"),
                             QStringLiteral("application/json"));
    malformed.body = QByteArrayLiteral(
        R"({"schemaVersion":"1","username":"epacs","password":"x","unexpected":true})");
    const auto malformedResponse = waitFor(api.login(malformed));
    QCOMPARE(malformedResponse.status, 400);
    QCOMPARE(QJsonDocument::fromJson(malformedResponse.body).object()
                 .value(QStringLiteral("code")).toString(),
             QStringLiteral("AUTH_REQUEST_INVALID"));
    QCOMPARE(events.size(),2);QCOMPARE(events[0].context.requestId,QString("origin-request"));
    QCOMPARE(events[0].context.reasonCode,QString("AUTH_ORIGIN_REJECTED"));
    QCOMPARE(events[1].context.reasonCode,QString("AUTH_REQUEST_INVALID"));
    QVERIFY(events[0].projectId.isEmpty());QCOMPARE(events[0].actorId,QString("anonymous"));
    QVERIFY(!events[0].context.sourceId.contains("192.0.2.4"));
    QVERIFY(!events[1].details.contains("password"));QVERIFY(!events[1].details.contains("username"));
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::userLookupRequiresSessionAndExactQuery()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    app::AuthenticationHttpApi api(worker, {});
    auto lookup = request(QStringLiteral("GET"),
                          QStringLiteral("/api/v1/iam/users"));
    lookup.query = QStringLiteral("projectId=project-1&userId=user-001");
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 401);

    lookup.query = QStringLiteral("projectId=project-1&userId=user-001&admin=true");
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 400);
    lookup.query = QStringLiteral("projectId=project-1&userId=user-001");
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued.has_value());
    backendState->issued = *issued;
    lookup.headers.insert(QStringLiteral("cookie"),
                          QString::fromLatin1(
                              app::AuthenticationHttpApi::sessionCookieName()
                              + '=' + issued->rawToken.toLatin1()));
    auto allowed = waitFor(api.lookupUser(lookup));
    QCOMPARE(allowed.status, 200);
    const auto payload = QJsonDocument::fromJson(allowed.body).object();
    QCOMPARE(payload.value(QStringLiteral("projectId")).toString(),
             QStringLiteral("project-1"));
    QCOMPARE(payload.value(QStringLiteral("user")).toObject()
                 .value(QStringLiteral("userId")).toString(),
             QStringLiteral("user-001"));
    QVERIFY(!allowed.body.contains("derivedKey"));
    QVERIFY(!allowed.body.contains(issued->rawToken.toLatin1()));

    auto directory = lookup;
    directory.query = QStringLiteral("projectId=project-1&limit=1");
    auto listed = waitFor(api.listUsers(directory));
    QCOMPARE(listed.status, 200);
    const auto listedPayload = QJsonDocument::fromJson(listed.body).object();
    QCOMPARE(listedPayload.value(QStringLiteral("users")).toArray().size(), 1);
    QVERIFY(listedPayload.value(QStringLiteral("nextAfterUserId")).isNull());
    QVERIFY(!listed.body.contains("derivedKey"));
    directory.query = QStringLiteral("projectId=project-1&limit=101");
    QCOMPARE(waitFor(api.listUsers(directory)).status, 400);
    directory.query = QStringLiteral("projectId=project-1&projectId=project-1");
    QCOMPARE(waitFor(api.listUsers(directory)).status, 400);
    directory.query = QStringLiteral("projectId=project-1");

    app::ProjectHttpApi projectApi(worker, {});
    auto projects = request(QStringLiteral("GET"),
                            QStringLiteral("/api/v1/projects"));
    QCOMPARE(waitFor(projectApi.listProjects(projects)).status, 401);
    projects.headers = lookup.headers;
    QCOMPARE(waitFor(projectApi.listProjects(projects)).status, 200);
    projects.query = QStringLiteral("limit=101");
    QCOMPARE(waitFor(projectApi.listProjects(projects)).status, 400);
    projects.query = QStringLiteral("limit=1&limit=2");
    QCOMPARE(waitFor(projectApi.listProjects(projects)).status, 400);
    projects.query.clear();

    backendState->allowUserLookup = false;
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 403);
    QCOMPARE(waitFor(api.listUsers(directory)).status, 403);
    QCOMPARE(waitFor(projectApi.listProjects(projects)).status, 403);
    backendState->allowUserLookup = true;
    lookup.query = QStringLiteral("projectId=other-project&userId=user-001");
    QCOMPARE(waitFor(api.lookupUser(lookup)).status, 404);
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::completesCookieSessionAndCsrfProtectedLogout()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    app::AuthenticationHttpApi api(worker, policy);

    auto login = request(QStringLiteral("POST"),
                         QStringLiteral("/api/v1/auth/login"));
    login.headers.insert(QStringLiteral("content-type"),
                         QStringLiteral("application/json; charset=utf-8"));
    login.body = QByteArrayLiteral(
        R"({"schemaVersion":"1","username":"test-operator","password":"unit-test-password","returnPath":"/ops"})");
    const auto loginResponse = waitFor(api.login(login));
    QCOMPARE(loginResponse.status, 200);
    QCOMPARE(backendState->sourceKey, QStringLiteral("ip:127.0.0.1"));
    const QJsonObject loginJson =
        QJsonDocument::fromJson(loginResponse.body).object();
    QCOMPARE(loginJson.value(QStringLiteral("schemaVersion")).toString(),
             QStringLiteral("1"));
    QVERIFY(!loginResponse.body.contains(backendState->issued.rawToken.toLatin1()));

    const auto setCookies = responseHeaders(
        loginResponse, QByteArrayLiteral("Set-Cookie"));
    QCOMPARE(setCookies.size(), 2);
    const QByteArray sessionToken = cookieValue(
        setCookies, app::AuthenticationHttpApi::sessionCookieName());
    const QByteArray csrfToken = loginJson.value(
        QStringLiteral("csrfToken")).toString().toLatin1();
    QCOMPARE(sessionToken.size(), 43);
    QCOMPARE(csrfToken.size(), 43);
    QVERIFY(setCookies[0].contains("Secure"));
    QVERIFY(setCookies[0].contains("SameSite=Strict"));
    QVERIFY(setCookies[0].contains("HttpOnly"));
    QVERIFY(setCookies[0].contains("; Path=/api;"));
    QVERIFY(setCookies[0].contains("Max-Age=34560000"));
    QVERIFY(setCookies[1].contains("; Path=/api/v1;"));
    QVERIFY(setCookies[1].contains("Max-Age=0"));

    auto current = request(QStringLiteral("GET"),
                           QStringLiteral("/api/v1/auth/me"));
    current.headers.remove(QStringLiteral("origin"));
    current.headers.insert(
        QStringLiteral("cookie"),
        QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()
                            + '=' + sessionToken));
    const auto currentResponse = waitFor(api.currentSession(current));
    QCOMPARE(currentResponse.status, 200);
    QVERIFY(responseHeaders(currentResponse, QByteArrayLiteral("Set-Cookie"))[0].contains("Max-Age=34560000"));
    QCOMPARE(QJsonDocument::fromJson(currentResponse.body).object()
                 .value(QStringLiteral("authzVersion")).toString(),
             QStringLiteral("7"));

    auto logout = request(QStringLiteral("POST"),
                          QStringLiteral("/api/v1/auth/logout"));
    logout.headers.insert(
        QStringLiteral("cookie"),
        QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()
                            + '=' + sessionToken));
    logout.headers.insert(QStringLiteral("x-csrf-token"),
                          QString::fromLatin1(QByteArray(43, 'a')));
    QCOMPARE(waitFor(api.logout(logout)).status, 403);

    logout.headers.insert(QStringLiteral("x-csrf-token"),
                          QString::fromLatin1(csrfToken));
    const auto logoutResponse = waitFor(api.logout(logout));
    QCOMPARE(logoutResponse.status, 200);
    QVERIFY(QJsonDocument::fromJson(logoutResponse.body).object()
                .value(QStringLiteral("loggedOut")).toBool());
    const auto cleared = responseHeaders(
        logoutResponse, QByteArrayLiteral("Set-Cookie"));
    QCOMPARE(cleared.size(), 2);
    QVERIFY(cleared[0].contains("Max-Age=0"));
    QVERIFY(cleared[0].contains("; Path=/api;"));
    QVERIFY(cleared[1].contains("; Path=/api/v1;"));
    QVERIFY(cleared[1].contains("Max-Age=0"));

    auto repeatedLogout = request(QStringLiteral("POST"),
                                  QStringLiteral("/api/v1/auth/logout"));
    QCOMPARE(waitFor(api.logout(repeatedLogout)).status, 200);

    const auto afterLogout = waitFor(api.currentSession(current));
    QCOMPARE(afterLogout.status, 401);
    QCOMPARE(QJsonDocument::fromJson(afterLogout.body).object()
                 .value(QStringLiteral("code")).toString(),
             QStringLiteral("AUTH_SESSION_INVALID"));
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::migratesAuthenticatedLegacySessionAcrossApiVersions()
{
    const auto backendState=state();backendState->loggedIn=true;
    const auto issued=identity::SessionTokenService{}.issue(backendState->user,QDateTime::currentDateTimeUtc());QVERIFY(issued);backendState->issued=*issued;
    identity::BoundedAuthenticationWorker worker([backendState](QString*){return std::make_unique<FakeIdentityBackend>(backendState);});QVERIFY(worker.start());
    app::AuthenticationHttpApi api(worker,{{QStringLiteral("https://scada.example.com")}});
    const QUrl meUrl(QStringLiteral("https://scada.example.com/api/v1/auth/me")),v2Url(QStringLiteral("https://scada.example.com/api/v2/alarms/anchor-replay"));
    const auto token=issued->rawToken.toLatin1();
    const auto oldHeader=app::AuthenticationHttpApi::sessionCookieName()+QByteArrayLiteral("=")+token+QByteArrayLiteral("; Path=/api/v1; Secure; HttpOnly; SameSite=Strict");
    QNetworkCookieJar jar;QVERIFY(jar.setCookiesFromUrl(QNetworkCookie::parseCookies(oldHeader),meUrl));
    QCOMPARE(jar.cookiesForUrl(meUrl).size(),1);QVERIFY(jar.cookiesForUrl(v2Url).isEmpty());
    auto current=request(QStringLiteral("GET"),QStringLiteral("/api/v1/auth/me"));current.headers.remove(QStringLiteral("origin"));current.headers.insert(QStringLiteral("cookie"),QString::fromLatin1(jar.cookiesForUrl(meUrl).first().toRawForm(QNetworkCookie::NameAndValueOnly)));
    const auto result=waitFor(api.currentSession(current));QCOMPARE(result.status,200);const auto cookies=responseHeaders(result,"Set-Cookie");QCOMPARE(cookies.size(),2);
    QCOMPARE(cookieValue(cookies,app::AuthenticationHttpApi::sessionCookieName()),token);QVERIFY(cookies.first().contains("; Path=/api;"));QVERIFY(cookies.last().contains("; Path=/api/v1;"));QVERIFY(cookies.last().contains("Max-Age=0"));
    for(const auto &header:cookies){QVERIFY(header.contains("Secure"));QVERIFY(header.contains("HttpOnly"));QVERIFY(header.contains("SameSite=Strict"));jar.setCookiesFromUrl(QNetworkCookie::parseCookies(header),meUrl);}
    QCOMPARE(jar.cookiesForUrl(meUrl).size(),1);QCOMPARE(jar.cookiesForUrl(v2Url).size(),1);QCOMPARE(jar.cookiesForUrl(v2Url).first().value(),token);
    QVERIFY(jar.cookiesForUrl(QUrl(QStringLiteral("https://scada.example.com/ops"))).isEmpty());QVERIFY(jar.cookiesForUrl(QUrl(QStringLiteral("https://scada.example.com/apix/v2"))).isEmpty());QVERIFY(jar.cookiesForUrl(QUrl(QStringLiteral("http://scada.example.com/api/v2"))).isEmpty());
    QVERIFY(!result.body.contains(token));backendState->loggedIn=false;
    const auto invalid=waitFor(api.currentSession(current));QCOMPARE(invalid.status,401);const auto cleared=responseHeaders(invalid,"Set-Cookie");QCOMPARE(cleared.size(),2);
    for(const auto &header:cleared){QVERIFY(header.contains("Max-Age=0"));jar.setCookiesFromUrl(QNetworkCookie::parseCookies(header),meUrl);}
    QVERIFY(jar.cookiesForUrl(meUrl).isEmpty());QVERIFY(jar.cookiesForUrl(v2Url).isEmpty());QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::rejectsDuplicateCookiesWithoutSelectingEitherPath()
{
    const auto backendState=state();backendState->loggedIn=true;const auto issued=identity::SessionTokenService{}.issue(backendState->user,QDateTime::currentDateTimeUtc());QVERIFY(issued);backendState->issued=*issued;
    identity::BoundedAuthenticationWorker worker([backendState](QString*){return std::make_unique<FakeIdentityBackend>(backendState);});QVERIFY(worker.start());
    app::AuthenticationHttpApi api(worker,{{QStringLiteral("https://scada.example.com")}});
    const auto pair=app::AuthenticationHttpApi::sessionCookieName()+'='+issued->rawToken.toLatin1();auto current=request(QStringLiteral("GET"),QStringLiteral("/api/v1/auth/me"));current.headers.insert(QStringLiteral("cookie"),QString::fromLatin1(pair+QByteArrayLiteral("; ")+pair));
    const auto response=waitFor(api.currentSession(current));QCOMPARE(response.status,401);QCOMPARE(backendState->currentSessionCalls.load(),0);const auto cleared=responseHeaders(response,"Set-Cookie");QCOMPARE(cleared.size(),2);QVERIFY(cleared[0].contains("; Path=/api;"));QVERIFY(cleared[1].contains("; Path=/api/v1;"));for(const auto &header:cleared)QVERIFY(header.contains("Max-Age=0"));
    auto logout=current;logout.method="POST";logout.path="/api/v1/auth/logout";logout.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(issued->rawToken.toLatin1())));
    const auto rejected=waitFor(api.logout(logout));QCOMPARE(rejected.status,403);QCOMPARE(responseHeaders(rejected,"Set-Cookie").size(),2);QVERIFY(backendState->loggedIn);QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::capturedSessionSecretIsDestroyedWhenContinuationIsCanceledOrThrows()
{
    for(bool exception:{false,true}){
        QPointer<ObservedSecret> lifetime;bool invoked=false;
        {
            QPromise<int> source;source.start();auto parent=source.future();
            auto token=std::make_unique<ObservedSecret>();lifetime=token.get();
            auto completion=parent.then(QtFuture::Launch::Sync,[guard=std::move(token),&invoked](int){Q_UNUSED(guard)invoked=true;return 1;});
            QVERIFY(!lifetime.isNull());
            if(exception)source.setException(std::make_exception_ptr(std::runtime_error("synthetic authentication failure")));
            else parent.cancel();
            source.finish();
            if(exception){bool caught=false;try{completion.result();}catch(...){caught=true;}QVERIFY(caught);}
            else{completion.waitForFinished();QVERIFY(completion.isCanceled());}
            QVERIFY(!invoked);
        }
        QVERIFY(lifetime.isNull());
    }
}

void TestAuthenticationHttpApi::publicationTaskRequiresCurrentProjectPublish()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker identities(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    auto reads = std::make_shared<std::atomic<int>>(0);
    project::BoundedPublicationPreparationWorker publications(
        [reads](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<FakePublicationTasks>(reads);
        });
    QVERIFY(identities.start());
    QVERIFY(publications.start());
    int onlineReads = 0;
    bool nodeOnline = false;
    app::ProjectHttpApi api(identities, {}, &publications, {}, nullptr, {},
        [&](QString projectId, QString nodeId) {
            ++onlineReads;
            if (projectId != QStringLiteral("project-1") || nodeId != QStringLiteral("node-1"))
                return QtFuture::makeReadyValueFuture(false);
            return QtFuture::makeReadyValueFuture(nodeOnline);
        });
    auto query = request(QStringLiteral("GET"),
                         QStringLiteral("/api/v1/publication-tasks"));
    query.query = QStringLiteral("projectId=project-1&publicationId=publication-1");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 401);
    auto source = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/publication-sources"));
    source.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-1&nodeId=node-1");
    QCOMPARE(waitFor(api.publicationSource(source)).status, 401);
    query.query += QStringLiteral("&admin=true");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 400);
    query.query = QStringLiteral("projectId=project-1&publicationId=publication-1");
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued);
    backendState->issued = *issued;
    query.headers.insert(QStringLiteral("cookie"),
        QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName()
                            + '=' + issued->rawToken.toLatin1()));
    source.headers.insert(QStringLiteral("cookie"),
        query.headers.value(QStringLiteral("cookie")));
    QCOMPARE(waitFor(api.publicationTask(query)).status, 403);
    QCOMPARE(waitFor(api.publicationSource(source)).status, 403);
    QCOMPARE(reads->load(), 0);

    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("publisher");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions.insert(QStringLiteral("project.publish"));
    backendState->authorization.bindings.append(binding);
    const auto allowed = waitFor(api.publicationTask(query));
    QCOMPARE(allowed.status, 200);
    const auto payload = QJsonDocument::fromJson(allowed.body).object();
    QCOMPARE(payload.value(QStringLiteral("status")),
             QJsonValue(QStringLiteral("actual_unknown")));
    QCOMPARE(payload.value(QStringLiteral("rowVersion")),
             QJsonValue(QStringLiteral("4")));
    QVERIFY(payload.value(QStringLiteral("expectedActualRevision")).isNull());
    QVERIFY(responseHeaders(allowed, QByteArrayLiteral("Cache-Control"))
                .contains(QByteArrayLiteral("no-store")));
    QCOMPARE(reads->load(), 1);
    QCOMPARE(onlineReads, 0); // Invalid/unauthorized source reads cannot observe a node.
    const auto sourceResponse = waitFor(api.publicationSource(source));
    QCOMPARE(sourceResponse.status, 200);
    const auto sourcePayload = QJsonDocument::fromJson(sourceResponse.body).object();
    QCOMPARE(sourcePayload.value(QStringLiteral("sourceRowVersion")),
             QJsonValue(QStringLiteral("2")));
    QCOMPARE(sourcePayload.value(QStringLiteral("expectedActualRevision")),
             QJsonValue(QStringLiteral("revision-current")));
    QCOMPARE(sourcePayload.value(QStringLiteral("activationRequired")), QJsonValue(false));
    QCOMPARE(sourcePayload.value(QStringLiteral("nodeOnline")), QJsonValue(false));
    QCOMPARE(onlineReads, 1);
    nodeOnline = true;
    const auto onlineSource = waitFor(api.publicationSource(source));
    QCOMPARE(onlineSource.status, 200);
    QCOMPARE(QJsonDocument::fromJson(onlineSource.body).object().value(QStringLiteral("nodeOnline")), QJsonValue(true));
    QCOMPARE(onlineReads, 2);
    QCOMPARE(reads->load(), 3);

    query.query = QStringLiteral("projectId=project%2D1&publicationId=publication%2D1");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 200);
    QCOMPARE(reads->load(), 4);

    query.query = QStringLiteral("projectId=project-1&publicationId=missing");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 404);
    query.query = QStringLiteral("projectId=project-2&publicationId=publication-1");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 403);
    QCOMPARE(reads->load(), 5);
    binding.projectId = QStringLiteral("project-2");
    binding.scopeId = binding.projectId;
    backendState->authorization.bindings.append(binding);
    QCOMPARE(waitFor(api.publicationTask(query)).status, 404);
    QCOMPARE(reads->load(), 6);
    query.query = QStringLiteral("projectId=project-1");
    const auto restored = waitFor(api.publicationTask(query));
    QCOMPARE(restored.status, 200);
    const auto restoredPayload = QJsonDocument::fromJson(restored.body).object();
    QCOMPARE(restoredPayload.value(QStringLiteral("publicationId")), QJsonValue(QStringLiteral("publication-1")));
    QCOMPARE(restoredPayload.value(QStringLiteral("sourceRowVersion")), QJsonValue(QStringLiteral("2")));
    query.query = QStringLiteral("projectId=project-2");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 404);
    query.query = QStringLiteral("projectId=project-1&publicationId=");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 400);
    query.query = QStringLiteral("projectId=project-1&projectId=project-1");
    QCOMPARE(waitFor(api.publicationTask(query)).status, 400);
    query.query = QStringLiteral("projectId=project-1");
    // Revoke between repository lookup and final response: no task metadata leaves.
    backendState->revokePublishOnCurrentSessionCall = backendState->currentSessionCalls.load() + 2;
    const auto revokedDuringRead = waitFor(api.publicationTask(query));
    QCOMPARE(revokedDuringRead.status, 403);
    QVERIFY(!revokedDuringRead.body.contains("publication-1"));
    backendState->authorization.bindings.clear();
    QCOMPARE(waitFor(api.publicationTask(query)).status, 403);
    backendState->loggedIn = false;
    QCOMPARE(waitFor(api.publicationTask(query)).status, 401);
    QVERIFY(publications.stop());
    QVERIFY(identities.stop());
}

void TestAuthenticationHttpApi::publicationTaskCreationRequiresCsrfAndCurrentAuthorization()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker identities(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    auto reads = std::make_shared<std::atomic<int>>(0);
    auto creations = std::make_shared<std::atomic<int>>(0);
    auto dispatches = std::make_shared<std::atomic<int>>(0);
    auto dispatchResult = std::make_shared<app::PublicationDispatchStartResult>(
        app::PublicationDispatchStartResult::Accepted);
    project::BoundedPublicationPreparationWorker publications(
        [reads, creations](QString *)
            -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<FakePublicationTasks>(reads, creations);
        });
    QVERIFY(identities.start());
    QVERIFY(publications.start());
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    app::ProjectHttpApi api(identities, policy,
        &publications,
        [dispatches, dispatchResult](project::PublicationTask task, QString token) {
            if (task.publicationId == QStringLiteral("publication-new")
                && !token.isEmpty()) ++*dispatches;
            return QtFuture::makeReadyValueFuture(*dispatchResult);
        }, nullptr,
        [dispatches](project::PublicationTask task, QString token) {
            if (task.publicationId == QStringLiteral("publication-1")
                && task.status == project::PublicationTaskStatus::ActualUnknown && !token.isEmpty()) ++*dispatches;
            return QtFuture::makeReadyValueFuture(app::PublicationDispatchStartResult::Accepted);
        });
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued);
    backendState->issued = *issued;
    const QString cookieValue = QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName()
        + '=' + issued->rawToken.toLatin1());
    auto me = request(QStringLiteral("GET"), QStringLiteral("/api/v1/auth/me"));
    me.headers.insert(QStringLiteral("cookie"), cookieValue);
    app::AuthenticationHttpApi identityApi(identities, policy);
    const auto meResponse = waitFor(identityApi.currentSession(me));
    QCOMPARE(meResponse.status, 200);
    const QString csrf = QJsonDocument::fromJson(meResponse.body).object()
        .value(QStringLiteral("csrfToken")).toString();
    QVERIFY(!csrf.isEmpty());

    auto cancel=request(QStringLiteral("POST"),QStringLiteral("/api/v1/publication-tasks/cancel"));
    cancel.headers.insert(QStringLiteral("content-type"),QStringLiteral("application/json"));
    cancel.headers.insert(QStringLiteral("cookie"),cookieValue);
    cancel.body=QJsonDocument(QJsonObject{{"schemaVersion","1"},{"projectId","project-1"},{"publicationId","publication-1"},{"nodeId","node-1"}}).toJson();
    QCOMPARE(waitFor(api.cancelPublicationTask(cancel)).status,403); // CSRF is mandatory
    cancel.headers.insert(QStringLiteral("x-csrf-token"),csrf);
    cancel.headers.insert(QStringLiteral("origin"),QStringLiteral("https://untrusted.example"));
    QCOMPARE(waitFor(api.cancelPublicationTask(cancel)).status,403);
    cancel.headers.insert(QStringLiteral("origin"),QStringLiteral("https://scada.example.com"));
    cancel.body="{}";QCOMPARE(waitFor(api.cancelPublicationTask(cancel)).status,400);

    auto create = request(QStringLiteral("POST"),
                          QStringLiteral("/api/v1/publication-tasks"));
    create.headers.insert(QStringLiteral("content-type"),
                          QStringLiteral("application/json"));
    create.headers.insert(QStringLiteral("cookie"), cookieValue);
    create.headers.insert(QStringLiteral("x-csrf-token"), csrf);
    QJsonObject body{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("publicationId"), QStringLiteral("publication-new")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("revisionId"), QStringLiteral("revision-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("sourceRowVersion"), QStringLiteral("2")},
        {QStringLiteral("artifactRowVersion"), QStringLiteral("1")},
        {QStringLiteral("expectedActualRevision"), QStringLiteral("revision-current")},
    };
    create.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createPublicationTask(create)).status, 403);
    QCOMPARE(creations->load(), 0);
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("publisher");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions.insert(QStringLiteral("project.publish"));
    backendState->authorization.bindings.append(binding);
    auto wrongOrdinaryBaseline = create;
    body.insert(QStringLiteral("expectedActualRevision"), QJsonValue(QJsonValue::Null));
    wrongOrdinaryBaseline.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createPublicationTask(wrongOrdinaryBaseline)).status, 400);
    body.insert(QStringLiteral("expectedActualRevision"),
                QStringLiteral("revision-current"));
    body.insert(QStringLiteral("activationRequired"), true);
    auto bypass = create;
    bypass.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createPublicationTask(bypass)).status, 400);
    QCOMPARE(creations->load(), 0);
    body.remove(QStringLiteral("activationRequired"));
    auto invalidCsrf = create;
    invalidCsrf.headers.insert(QStringLiteral("x-csrf-token"),
                               QString(43, QChar('x')));
    QCOMPARE(waitFor(api.createPublicationTask(invalidCsrf)).status, 403);
    QCOMPARE(creations->load(), 0);
    auto malformed = create;
    body.insert(QStringLiteral("approved"), true);
    malformed.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createPublicationTask(malformed)).status, 400);
    QCOMPARE(creations->load(), 0);
    auto otherProject = create;
    body.remove(QStringLiteral("approved"));
    body.insert(QStringLiteral("projectId"), QStringLiteral("project-2"));
    otherProject.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createPublicationTask(otherProject)).status, 403);
    QCOMPARE(creations->load(), 0);
    const auto created = waitFor(api.createPublicationTask(create));
    QCOMPARE(created.status, 201);
    const auto payload = QJsonDocument::fromJson(created.body).object();
    QCOMPARE(payload.value(QStringLiteral("publicationId")),
             QJsonValue(QStringLiteral("publication-new")));
    QCOMPARE(payload.value(QStringLiteral("status")),
             QJsonValue(QStringLiteral("pending_authorization")));
    QVERIFY(!created.body.contains(issued->rawToken.toLatin1()));
    QCOMPARE(creations->load(), 1);
    auto dispatch = request(QStringLiteral("POST"),
                            QStringLiteral("/api/v1/publication-tasks/dispatch"));
    dispatch.headers = create.headers;
    QJsonObject dispatchBody{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("publicationId"), QStringLiteral("publication-new")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
    };
    dispatch.body = QJsonDocument(dispatchBody).toJson(QJsonDocument::Compact);
    auto rejectedCsrf = dispatch;
    rejectedCsrf.headers.remove(QStringLiteral("x-csrf-token"));
    QCOMPARE(waitFor(api.dispatchPublicationTask(rejectedCsrf)).status, 403);
    dispatchBody.insert(QStringLiteral("approved"), true);
    auto rejectedApproval = dispatch;
    rejectedApproval.body = QJsonDocument(dispatchBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.dispatchPublicationTask(rejectedApproval)).status, 400);
    dispatchBody.remove(QStringLiteral("approved"));
    dispatchBody.insert(QStringLiteral("nodeId"), QStringLiteral("node-2"));
    auto wrongNode = dispatch;
    wrongNode.body = QJsonDocument(dispatchBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.dispatchPublicationTask(wrongNode)).status, 409);
    QCOMPARE(dispatches->load(), 0);
    const auto accepted = waitFor(api.dispatchPublicationTask(dispatch));
    QCOMPARE(accepted.status, 202);
    QCOMPARE(QJsonDocument::fromJson(accepted.body).object()
                 .value(QStringLiteral("accepted")), QJsonValue(true));
    QCOMPARE(dispatches->load(), 1);
    *dispatchResult = app::PublicationDispatchStartResult::NodeRecovering;
    const auto recovering = waitFor(api.dispatchPublicationTask(dispatch));
    QCOMPARE(recovering.status, 409);
    QCOMPARE(QJsonDocument::fromJson(recovering.body).object().value(QStringLiteral("code")),
             QJsonValue(QStringLiteral("PUBLICATION_NODE_RECOVERING")));
    *dispatchResult = app::PublicationDispatchStartResult::Accepted;
    QCOMPARE(dispatches->load(), 2);
    QCOMPARE(waitFor(api.reconcilePublicationTask(dispatch)).status, 409);
    auto activation = create;
    body.insert(QStringLiteral("projectId"), QStringLiteral("project-1"));
    body.insert(QStringLiteral("publicationId"), QStringLiteral("publication-activation"));
    body.insert(QStringLiteral("expectedActualRevision"), QJsonValue(QJsonValue::Null));
    activation.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createActivationTask(activation)).status, 403);
    QCOMPARE(creations->load(), 1);
    QCOMPARE(waitFor(api.createActivationTask(create)).status, 400);
    binding.permissions.insert(QStringLiteral("project.activate"));
    backendState->authorization.bindings[0] = binding;
    const auto activated = waitFor(api.createActivationTask(activation));
    QCOMPARE(activated.status, 201);
    QCOMPARE(creations->load(), 2);
    auto activationSource = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/publication-sources"));
    activationSource.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-1&nodeId=node-1");
    activationSource.headers.insert(QStringLiteral("cookie"), cookieValue);
    const auto firstSource = waitFor(api.publicationSource(activationSource));
    QCOMPARE(firstSource.status, 200);
    const auto firstSourcePayload = QJsonDocument::fromJson(firstSource.body).object();
    QCOMPARE(firstSourcePayload.value(QStringLiteral("activationRequired")),
             QJsonValue(true));
    QVERIFY(firstSourcePayload.value(QStringLiteral("expectedActualRevision")).isNull());
    auto activationDispatch = dispatch;
    dispatchBody.insert(QStringLiteral("publicationId"),
                        QStringLiteral("publication-activation"));
    dispatchBody.insert(QStringLiteral("nodeId"), QStringLiteral("node-1"));
    activationDispatch.body = QJsonDocument(dispatchBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.dispatchPublicationTask(activationDispatch)).status, 202);
    QCOMPARE(dispatches->load(), 2);
    binding.permissions.remove(QStringLiteral("project.activate"));
    backendState->authorization.bindings[0] = binding;
    QCOMPARE(waitFor(api.dispatchPublicationTask(activationDispatch)).status, 403);
    QCOMPARE(waitFor(api.publicationSource(activationSource)).status, 403);
    auto reconcile = dispatch;
    reconcile.path = QStringLiteral("/api/v1/publication-tasks/reconcile");
    auto reconcileBody = QJsonDocument::fromJson(dispatch.body).object();
    reconcileBody.insert(QStringLiteral("publicationId"), QStringLiteral("publication-1"));
    reconcileBody.insert(QStringLiteral("nodeId"), QStringLiteral("node-1"));
    reconcile.body = QJsonDocument(reconcileBody).toJson(QJsonDocument::Compact);
    auto noCsrf = reconcile; noCsrf.headers.remove(QStringLiteral("x-csrf-token"));
    QCOMPARE(waitFor(api.reconcilePublicationTask(noCsrf)).status, 403);
    auto injected = reconcile; reconcileBody.insert(QStringLiteral("actualRevision"), QStringLiteral("revision-1"));
    injected.body = QJsonDocument(reconcileBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.reconcilePublicationTask(injected)).status, 400);
    QCOMPARE(waitFor(api.reconcilePublicationTask(reconcile)).status, 202);
    QCOMPARE(dispatches->load(), 3);
    auto blocked = create;
    auto blockedBody = QJsonDocument::fromJson(create.body).object();
    blockedBody.insert(QStringLiteral("publicationId"), QStringLiteral("publication-conflict"));
    blocked.body = QJsonDocument(blockedBody).toJson(QJsonDocument::Compact);
    const auto conflict = waitFor(api.createPublicationTask(blocked));
    QCOMPARE(conflict.status, 409);
    const auto conflictBody = QJsonDocument::fromJson(conflict.body).object();
    QCOMPARE(conflictBody.value(QStringLiteral("code")), QJsonValue(QStringLiteral("PUBLICATION_UNSETTLED_TASK")));
    QCOMPARE(conflictBody.value(QStringLiteral("relatedPublicationId")), QJsonValue(QStringLiteral("publication-1")));
    blockedBody.insert(QStringLiteral("projectId"), QStringLiteral("project-2"));
    blocked.body = QJsonDocument(blockedBody).toJson(QJsonDocument::Compact);
    const auto outOfScope = waitFor(api.createPublicationTask(blocked));
    QCOMPARE(outOfScope.status, 403);
    QVERIFY(!QJsonDocument::fromJson(outOfScope.body).object().contains(QStringLiteral("relatedPublicationId")));
    backendState->authorization.bindings.clear();
    QCOMPARE(waitFor(api.dispatchPublicationTask(dispatch)).status, 403);
    QCOMPARE(waitFor(api.reconcilePublicationTask(reconcile)).status, 403);
    QCOMPARE(dispatches->load(), 3);
    QVERIFY(publications.stop());
    QVERIFY(identities.stop());
}

void TestAuthenticationHttpApi::draftModelFailuresAreSafeAndActionable()
{
    const auto backendState = state();
    backendState->loggedIn = true;
    identity::BoundedAuthenticationWorker identities(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    auto reads = std::make_shared<std::atomic<int>>(0);
    auto writes = std::make_shared<std::atomic<int>>(0);
    auto creates = std::make_shared<std::atomic<int>>(0);
    auto channels = std::make_shared<std::atomic<int>>(0);
    project::BoundedDraftArtifactWorker drafts(
        [reads, writes, creates, channels](QString *) -> std::unique_ptr<project::IDraftArtifactOperations> {
            return std::make_unique<FakeDraftArtifacts>(reads, writes, creates, channels);
        });
    QVERIFY(identities.start());
    QVERIFY(drafts.start());
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued);
    backendState->issued = *issued;
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("editor");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions.insert(QStringLiteral("project.edit"));
    backendState->authorization.bindings.append(binding);
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    app::ProjectHttpApi api(identities, policy, nullptr, {}, &drafts);
    const QString cookieValue = QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName() + '=' + issued->rawToken.toLatin1());
    auto me = request(QStringLiteral("GET"), QStringLiteral("/api/v1/auth/me"));
    me.headers.insert(QStringLiteral("cookie"), cookieValue);
    app::AuthenticationHttpApi identityApi(identities, policy);
    const auto meResponse = waitFor(identityApi.currentSession(me));
    QCOMPARE(meResponse.status, 200);
    auto save = request(QStringLiteral("POST"), QStringLiteral("/api/v1/draft-artifacts"));
    save.headers.insert(QStringLiteral("cookie"), cookieValue);
    save.headers.insert(QStringLiteral("content-type"), QStringLiteral("application/json"));
    save.headers.insert(QStringLiteral("x-csrf-token"), QJsonDocument::fromJson(meResponse.body)
        .object().value(QStringLiteral("csrfToken")).toString());
    const QList<QPair<QString, QString>> failures{
        {QStringLiteral("MODEL_INPUT_CHANNEL_INVALID"), QStringLiteral("启用的输入引用了停用或不存在的采集设备。请检查设备启用状态或停用相关输入。")},
        {QStringLiteral("MODEL_NODE_NO_ENABLED_CHANNELS"), QStringLiteral("目标节点没有启用的采集通道。请检查设备启用状态和负责节点。")},
        {QStringLiteral("MODEL_DUPLICATE_ACQUISITION"), QStringLiteral("启用设备的地址、端口和公共地址重复。请核对采集来源。")},
        {QStringLiteral("MODEL_POINT_MULTIPLE_WRITERS"), QStringLiteral("一个逻辑点有多个启用来源。请只保留一个启用输入后重试。")},
        {QStringLiteral("MODEL_UNKNOWN"), QStringLiteral("节点草稿模型无效")}};
    for (const auto &failure : failures) {
        save.body = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("projectId"), QStringLiteral("project-1")},
            {QStringLiteral("revisionId"), QStringLiteral("revision-1")},
            {QStringLiteral("nodeId"), failure.first},
            {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("2")},
            {QStringLiteral("expectedArtifactRowVersion"), QStringLiteral("0")}}).toJson(QJsonDocument::Compact);
        const auto response = waitFor(api.saveDraftArtifact(save));
        QCOMPARE(response.status, 400);
        const auto payload = QJsonDocument::fromJson(response.body).object();
        QCOMPARE(payload.value(QStringLiteral("code")), QJsonValue(QStringLiteral("DRAFT_ARTIFACT_INVALID")));
        QCOMPARE(payload.value(QStringLiteral("message")), QJsonValue(failure.second));
        QVERIFY(!response.body.contains("/private/"));
        QVERIFY(!response.body.contains("unsafe backend detail"));
        QVERIFY(!response.body.contains("MODEL_"));
    }
    save.body = QJsonDocument(QJsonObject{
        {"schemaVersion", "1"}, {"projectId", "project-1"}, {"revisionId", "revision-1"},
        {"nodeId", "point-limit"}, {"expectedRevisionRowVersion", "2"},
        {"expectedArtifactRowVersion", "0"}}).toJson(QJsonDocument::Compact);
    const auto capacity = waitFor(api.saveDraftArtifact(save));
    QCOMPARE(capacity.status, 422);
    QCOMPARE(QJsonDocument::fromJson(capacity.body).object().value("code"), QJsonValue("DRAFT_ARTIFACT_POINT_LIMIT"));
    QVERIFY(!capacity.body.contains("AUTH_UNAVAILABLE"));
    QCOMPARE(writes->load(), failures.size()+1);
    QCOMPARE(creates->load(), 0);
    QVERIFY(drafts.stop());
    QVERIFY(identities.stop());
}

void TestAuthenticationHttpApi::draftRevisionListIsReadOnlyAndScoped()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker identities(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    auto reads = std::make_shared<std::atomic<int>>(0);
    auto writes = std::make_shared<std::atomic<int>>(0);
    auto creates = std::make_shared<std::atomic<int>>(0);
    auto channels = std::make_shared<std::atomic<int>>(0);
    project::BoundedDraftArtifactWorker drafts(
        [reads, writes, creates, channels](QString *) -> std::unique_ptr<project::IDraftArtifactOperations> {
            return std::make_unique<FakeDraftArtifacts>(reads, writes, creates, channels);
        });
    QVERIFY(identities.start());
    QVERIFY(drafts.start());
    app::AuthenticationHttpPolicy policy;
    app::ProjectHttpApi api(identities, policy, nullptr, {}, &drafts);
    auto query = request(QStringLiteral("GET"), QStringLiteral("/api/v1/draft-revisions/list"));
    query.query = QStringLiteral("projectId=project-1");
    QCOMPARE(waitFor(api.draftRevisionList(query)).status, 401);
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued);
    backendState->issued = *issued;
    query.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName() + '=' + issued->rawToken.toLatin1()));
    QCOMPARE(waitFor(api.draftRevisionList(query)).status, 403);
    QCOMPARE(reads->load(), 0);
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("editor");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions.insert(QStringLiteral("project.edit"));
    backendState->authorization.bindings.append(binding);
    const auto response = waitFor(api.draftRevisionList(query));
    QCOMPARE(response.status, 200);
    const auto payload = QJsonDocument::fromJson(response.body).object();
    QCOMPARE(payload.value(QStringLiteral("schemaVersion")), QJsonValue(QStringLiteral("1")));
    QCOMPARE(payload.value(QStringLiteral("activeRevisionId")), QJsonValue(QStringLiteral("published-base")));
    QCOMPARE(payload.value(QStringLiteral("projectRowVersion")), QJsonValue(QStringLiteral("9007199254740993")));
    const auto items = payload.value(QStringLiteral("drafts")).toArray();
    QCOMPARE(items.size(), 3);
    QCOMPARE(items[0].toObject().value(QStringLiteral("revisionNumber")), QJsonValue(QStringLiteral("10")));
    QCOMPARE(items[0].toObject().value(QStringLiteral("rowVersion")), QJsonValue(QStringLiteral("9007199254740995")));
    QCOMPARE(items[0].toObject().value(QStringLiteral("changeNote")), QJsonValue(QStringLiteral("设备点表草稿")));
    QVERIFY(items[0].toObject().value(QStringLiteral("updatedAtUtc")).toString().endsWith('Z'));
    QVERIFY(!items[0].toObject().contains(QStringLiteral("forwardRuntimeModelJson")));
    QVERIFY(payload.value(QStringLiteral("nextBeforeRevisionNumber")).isNull());
    QVERIFY(responseHeaders(response, QByteArrayLiteral("Cache-Control"))
        .contains(QByteArrayLiteral("no-store")));
    query.query = QStringLiteral("projectId=project-1&limit=1");
    const auto first = QJsonDocument::fromJson(waitFor(api.draftRevisionList(query)).body).object();
    QCOMPARE(first.value(QStringLiteral("drafts")).toArray().size(), 1);
    QCOMPARE(first.value(QStringLiteral("nextBeforeRevisionNumber")), QJsonValue(QStringLiteral("10")));
    query.query = QStringLiteral("projectId=project-1&limit=1&beforeRevisionNumber=10");
    const auto second = QJsonDocument::fromJson(waitFor(api.draftRevisionList(query)).body).object();
    QCOMPARE(second.value(QStringLiteral("drafts")).toArray()[0].toObject()
        .value(QStringLiteral("revisionNumber")), QJsonValue(QStringLiteral("8")));
    QCOMPARE(second.value(QStringLiteral("nextBeforeRevisionNumber")), QJsonValue(QStringLiteral("8")));
    query.query = QStringLiteral("projectId=project-1&beforeRevisionNumber=3");
    const auto empty = QJsonDocument::fromJson(waitFor(api.draftRevisionList(query)).body).object();
    QVERIFY(empty.value(QStringLiteral("drafts")).toArray().isEmpty());
    QVERIFY(empty.value(QStringLiteral("nextBeforeRevisionNumber")).isNull());
    const int beforeInvalid = reads->load();
    for (const auto &invalid : {QStringLiteral(""), QStringLiteral("limit=1"),
            QStringLiteral("projectId=project-1&projectId=project-1"),
            QStringLiteral("projectId=project-1&admin=true"),
            QStringLiteral("projectId=project-1&limit=0"), QStringLiteral("projectId=project-1&limit=51"),
            QStringLiteral("projectId=project-1&limit=01"), QStringLiteral("projectId=project-1&limit=1&limit=1"),
            QStringLiteral("projectId=project-1&beforeRevisionNumber="),
            QStringLiteral("projectId=project-1&beforeRevisionNumber=0"),
            QStringLiteral("projectId=project-1&beforeRevisionNumber=-1"),
            QStringLiteral("projectId=project-1&beforeRevisionNumber=18446744073709551616"),
            QStringLiteral("projectId=project-1&beforeRevisionNumber=3&beforeRevisionNumber=3")}) {
        query.query = invalid;
        QCOMPARE(waitFor(api.draftRevisionList(query)).status, 400);
    }
    QCOMPARE(reads->load(), beforeInvalid);
    query.query = QStringLiteral("projectId=project-1");
    auto unexpectedBody = query;
    unexpectedBody.body = QByteArrayLiteral("{}");
    QCOMPARE(waitFor(api.draftRevisionList(unexpectedBody)).status, 400);
    for (const auto &failure : {QPair<quint64, int>{1000, 404}, {1001, 409}, {1002, 503}, {1003, 503}}) {
        query.query = QStringLiteral("projectId=project-1&beforeRevisionNumber=%1").arg(failure.first);
        QCOMPARE(waitFor(api.draftRevisionList(query)).status, failure.second);
    }
    const int beforeScope = reads->load();
    auto otherBinding = binding;
    otherBinding.projectId = QStringLiteral("project-2");
    otherBinding.scopeId = otherBinding.projectId;
    otherBinding.permissions = {QStringLiteral("channel.edit")};
    backendState->authorization.bindings.append(otherBinding);
    query.query = QStringLiteral("projectId=project-2");
    QCOMPARE(waitFor(api.draftRevisionList(query)).status, 403);
    backendState->authorization.bindings.clear();
    query.query = QStringLiteral("projectId=project-1");
    QCOMPARE(waitFor(api.draftRevisionList(query)).status, 403);
    QCOMPARE(reads->load(), beforeScope);
    QCOMPARE(writes->load(), 0);
    QCOMPARE(creates->load(), 0);
    QCOMPARE(channels->load(), 0);
    backendState->authorization.bindings.append(binding);
    identity::CurrentSessionRequest sessionRequest;
    sessionRequest.rawToken = issued->rawToken;
    sessionRequest.nowUtc = QDateTime::currentDateTimeUtc();
    auto staleSession = FakeIdentityBackend(backendState).currentSession(sessionRequest);
    staleSession.evaluatedAtUtc = QDateTime::currentDateTimeUtc().addSecs(-3);
    auto staleRead = drafts.submitListDrafts({QStringLiteral("project-1"), 0, 50}, staleSession);
    QVERIFY(staleRead.accepted());
    QTRY_VERIFY_WITH_TIMEOUT(staleRead.result.isFinished(), 3000);
    QVERIFY(!staleRead.result.result());
    QCOMPARE(staleRead.result.result().error().code, persistence::DbErrorCode::PermissionDenied);
    QCOMPARE(reads->load(), beforeScope);
    QVERIFY(drafts.stop());
    QCOMPARE(waitFor(api.draftRevisionList(query)).status, 503);
    QVERIFY(identities.stop());
}

void TestAuthenticationHttpApi::draftArtifactRequiresEditAndCurrentVersions()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker identities(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    auto reads = std::make_shared<std::atomic<int>>(0);
    auto writes = std::make_shared<std::atomic<int>>(0);
    auto creates = std::make_shared<std::atomic<int>>(0);
    auto channels = std::make_shared<std::atomic<int>>(0);
    project::BoundedDraftArtifactWorker drafts(
        [reads, writes, creates, channels](QString *) -> std::unique_ptr<project::IDraftArtifactOperations> {
            return std::make_unique<FakeDraftArtifacts>(reads, writes, creates, channels);
        });
    QVERIFY(identities.start());
    QVERIFY(drafts.start());
    app::AuthenticationHttpPolicy policy;
    policy.allowedOrigins = {QStringLiteral("https://scada.example.com")};
    app::ProjectHttpApi api(identities, policy,
        nullptr, {}, &drafts);
    auto query = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/draft-artifacts"));
    query.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-1&nodeId=node-1");
    QCOMPARE(waitFor(api.draftArtifactVersions(query)).status, 401);
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued);
    backendState->issued = *issued;
    const QString cookieValue = QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName()
        + '=' + issued->rawToken.toLatin1());
    query.headers.insert(QStringLiteral("cookie"), cookieValue);
    QCOMPARE(waitFor(api.draftArtifactVersions(query)).status, 403);
    QCOMPARE(reads->load(), 0);
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("editor");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions.insert(QStringLiteral("project.edit"));
    backendState->authorization.bindings.append(binding);
    const auto versions = waitFor(api.draftArtifactVersions(query));
    QCOMPARE(versions.status, 200);
    const auto payload = QJsonDocument::fromJson(versions.body).object();
    QCOMPARE(payload.value(QStringLiteral("revisionRowVersion")),
             QJsonValue(QStringLiteral("2")));
    QCOMPARE(payload.value(QStringLiteral("artifactRowVersion")),
             QJsonValue(QStringLiteral("0")));
    QCOMPARE(reads->load(), 1);
    auto otherProject = query;
    otherProject.query = QStringLiteral(
        "projectId=project-2&revisionId=revision-1&nodeId=node-1");
    QCOMPARE(waitFor(api.draftArtifactVersions(otherProject)).status, 403);
    QCOMPARE(reads->load(), 1);

    auto save = request(QStringLiteral("POST"),
        QStringLiteral("/api/v1/draft-artifacts"));
    save.headers.insert(QStringLiteral("cookie"), cookieValue);
    save.headers.insert(QStringLiteral("content-type"),
                        QStringLiteral("application/json"));
    QJsonObject body{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("revisionId"), QStringLiteral("revision-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("2")},
        {QStringLiteral("expectedArtifactRowVersion"), QStringLiteral("0")},
    };
    save.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.saveDraftArtifact(save)).status, 403);
    QCOMPARE(writes->load(), 0);
    auto me = request(QStringLiteral("GET"), QStringLiteral("/api/v1/auth/me"));
    me.headers.insert(QStringLiteral("cookie"), cookieValue);
    app::AuthenticationHttpApi identityApi(identities, policy);
    const auto meResponse = waitFor(identityApi.currentSession(me));
    QCOMPARE(meResponse.status, 200);
    save.headers.insert(QStringLiteral("x-csrf-token"),
        QJsonDocument::fromJson(meResponse.body).object()
            .value(QStringLiteral("csrfToken")).toString());
    body.insert(QStringLiteral("approved"), true);
    auto bypass = save;
    bypass.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.saveDraftArtifact(bypass)).status, 400);
    QCOMPARE(writes->load(), 0);
    body.remove(QStringLiteral("approved"));
    body.insert(QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("1"));
    auto stale = save;
    stale.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.saveDraftArtifact(stale)).status, 409);
    QCOMPARE(writes->load(), 1);
    const auto saved = waitFor(api.saveDraftArtifact(save));
    QCOMPARE(saved.status, 200);
    QCOMPARE(QJsonDocument::fromJson(saved.body).object()
                 .value(QStringLiteral("artifactRowVersion")),
             QJsonValue(QStringLiteral("1")));
    QCOMPARE(writes->load(), 2);
    // Bundle preparation is an explicit server-side operation. Adapters that
    // do not implement it remain closed; client-provided model bytes cannot mix.
    auto bundle=save;
    auto bundleBody=QJsonDocument::fromJson(save.body).object();bundleBody.insert("artifactFormat","bundle_v1");
    bundle.body=QJsonDocument(bundleBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.saveDraftArtifact(bundle)).status,503);
    QCOMPARE(writes->load(),2);
    bundleBody.insert("runtimeModelBase64","e30=");bundle.body=QJsonDocument(bundleBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.saveDraftArtifact(bundle)).status,400);
    bundleBody.remove("runtimeModelBase64");bundleBody["artifactFormat"]="unknown";bundle.body=QJsonDocument(bundleBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.saveDraftArtifact(bundle)).status,400);
    QCOMPARE(writes->load(),2);
    auto createDraft = request(QStringLiteral("POST"),
        QStringLiteral("/api/v1/draft-revisions"));
    createDraft.headers = save.headers;
    QJsonObject draftBody{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("revisionId"), QStringLiteral("revision-new")},
        {QStringLiteral("expectedActiveRevisionId"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("expectedProjectRowVersion"), QStringLiteral("3")},
        {QStringLiteral("changeNote"), QStringLiteral("测试草稿")},
    };
    createDraft.body = QJsonDocument(draftBody).toJson(QJsonDocument::Compact);
    auto unsafeDraft = createDraft;
    draftBody.insert(QStringLiteral("approved"), true);
    unsafeDraft.body = QJsonDocument(draftBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftRevision(unsafeDraft)).status, 400);
    QCOMPARE(creates->load(), 0);
    draftBody.remove(QStringLiteral("approved"));
    draftBody.insert(QStringLiteral("expectedProjectRowVersion"), QStringLiteral("2"));
    auto staleDraft = createDraft;
    staleDraft.body = QJsonDocument(draftBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftRevision(staleDraft)).status, 409);
    QCOMPARE(creates->load(), 1);
    const auto createdDraft = waitFor(api.createDraftRevision(createDraft));
    QCOMPARE(createdDraft.status, 201);
    const auto draftPayload = QJsonDocument::fromJson(createdDraft.body).object();
    QCOMPARE(draftPayload.value(QStringLiteral("revisionId")),
             QJsonValue(QStringLiteral("revision-new")));
    QCOMPARE(draftPayload.value(QStringLiteral("rowVersion")),
             QJsonValue(QStringLiteral("1")));
    QVERIFY(draftPayload.value(QStringLiteral("basedOnRevisionId")).isNull());
    QCOMPARE(creates->load(), 2);
    auto findDraft = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/draft-revisions"));
    findDraft.headers.insert(QStringLiteral("cookie"), cookieValue);
    findDraft.query = QStringLiteral("projectId=project-1&revisionId=revision-new");
    QCOMPARE(waitFor(api.draftRevision(findDraft)).status, 200);
    findDraft.query = QStringLiteral("projectId=project-1&revisionId=missing");
    QCOMPARE(waitFor(api.draftRevision(findDraft)).status, 404);
    findDraft.query = QStringLiteral("projectId=project-1&revisionId=revision-new&admin=true");
    QCOMPARE(waitFor(api.draftRevision(findDraft)).status, 400);
    findDraft.query = QStringLiteral("projectId=project-1&revisionId=revision-new");
    auto createChannel = request(QStringLiteral("POST"),
        QStringLiteral("/api/v1/draft-channels"));
    createChannel.headers = save.headers;
    const QJsonObject iec104{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("configType"), QStringLiteral("iec104Client")},
        {QStringLiteral("remoteAddress"), QStringLiteral("127.0.0.1")},
        {QStringLiteral("port"), 2404},
        {QStringLiteral("localAddress"), QStringLiteral("")},
        {QStringLiteral("commonAddress"), 1},
        {QStringLiteral("stationTimeZone"), QStringLiteral("")},
        {QStringLiteral("autoReconnect"), true},
        {QStringLiteral("reconnectIntervalMs"), 5000},
        {QStringLiteral("automaticGeneralInterrogation"), true}};
    QJsonObject channelBody{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("revisionId"), QStringLiteral("revision-new")},
        {QStringLiteral("channelId"), QStringLiteral("channel-new")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("1")},
        {QStringLiteral("enabled"), false},
        {QStringLiteral("iec104Client"), iec104}};
    createChannel.body = QJsonDocument(channelBody).toJson(QJsonDocument::Compact);
    auto findChannel = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/draft-channels"));
    findChannel.headers.insert(QStringLiteral("cookie"), cookieValue);
    findChannel.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new&channelId=channel-new");
    auto channelRevision = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/draft-channels/revision"));
    channelRevision.headers.insert(QStringLiteral("cookie"), cookieValue);
    channelRevision.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new");
    QCOMPARE(waitFor(api.createDraftChannel(createChannel)).status, 403);
    QCOMPARE(waitFor(api.draftChannel(findChannel)).status, 403);
    QCOMPARE(waitFor(api.draftChannelRevision(channelRevision)).status, 403);
    auto listChannels = channelRevision;
    listChannels.path = QStringLiteral("/api/v1/draft-channels/list");
    QCOMPARE(waitFor(api.draftChannelList(listChannels)).status, 403);
    auto updateChannel = createChannel;
    updateChannel.method = QStringLiteral("PUT");
    auto updateBody = channelBody;
    updateBody.insert(QStringLiteral("expectedChannelRowVersion"), QStringLiteral("1"));
    updateChannel.body = QJsonDocument(updateBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftChannel(updateChannel)).status, 403);
    auto deleteChannel = createChannel;
    deleteChannel.method = QStringLiteral("DELETE");
    QJsonObject deleteBody{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("revisionId"), QStringLiteral("revision-new")},
        {QStringLiteral("channelId"), QStringLiteral("channel-new")},
        {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("1")},
        {QStringLiteral("expectedChannelRowVersion"), QStringLiteral("1")}};
    deleteChannel.body = QJsonDocument(deleteBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.deleteDraftChannel(deleteChannel)).status, 403);
    QCOMPARE(channels->load(), 0);
    binding.permissions.insert(QStringLiteral("channel.edit"));
    backendState->authorization.bindings[0] = binding;
    channelBody.insert(QStringLiteral("approved"), true);
    auto bypassChannel = createChannel;
    bypassChannel.body = QJsonDocument(channelBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftChannel(bypassChannel)).status, 400);
    channelBody.remove(QStringLiteral("approved"));
    channelBody.insert(QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("2"));
    auto staleChannel = createChannel;
    staleChannel.body = QJsonDocument(channelBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftChannel(staleChannel)).status, 409);
    QCOMPARE(channels->load(), 1);
    const auto createdChannel = waitFor(api.createDraftChannel(createChannel));
    QCOMPARE(createdChannel.status, 201);
    QCOMPARE(QJsonDocument::fromJson(createdChannel.body).object()
                 .value(QStringLiteral("channelId")),
             QJsonValue(QStringLiteral("channel-new")));
    QCOMPARE(channels->load(), 2);
    const auto channelPage = waitFor(api.draftChannelList(listChannels));
    QCOMPARE(channelPage.status, 200);
    const auto channelPageBody = QJsonDocument::fromJson(channelPage.body).object();
    QCOMPARE(channelPageBody.value(QStringLiteral("revisionRowVersion")), QJsonValue(QStringLiteral("1")));
    QCOMPARE(channelPageBody.value(QStringLiteral("channels")).toArray().size(), 1);
    QVERIFY(channelPageBody.value(QStringLiteral("nextAfterChannelId")).isNull());
    auto invalidList = listChannels;
    for (const auto &query : {QStringLiteral("&projectId=project-1"), QStringLiteral("&limit=101"),
                             QStringLiteral("&limit=01"), QStringLiteral("&approved=true")}) {
        invalidList.query = listChannels.query + query;
        QCOMPARE(waitFor(api.draftChannelList(invalidList)).status, 400);
    }
    listChannels.query += QStringLiteral("&afterChannelId=channel-new&limit=1");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.draftChannelList(listChannels)).body)
                 .object().value(QStringLiteral("channels")).toArray().size(), 0);
    auto noCsrfUpdate = updateChannel;
    noCsrfUpdate.headers.remove(QStringLiteral("x-csrf-token"));
    QCOMPARE(waitFor(api.updateDraftChannel(noCsrfUpdate)).status, 403);
    auto staleUpdate = updateChannel;
    updateBody.insert(QStringLiteral("expectedChannelRowVersion"), QStringLiteral("2"));
    staleUpdate.body = QJsonDocument(updateBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftChannel(staleUpdate)).status, 409);
    const auto updatedChannel = waitFor(api.updateDraftChannel(updateChannel));
    QCOMPARE(updatedChannel.status, 200);
    QCOMPARE(QJsonDocument::fromJson(updatedChannel.body).object().value(QStringLiteral("rowVersion")), QJsonValue(QStringLiteral("2")));
    auto invalidUpdate = createChannel;
    invalidUpdate.method = QStringLiteral("PUT");
    QCOMPARE(waitFor(api.updateDraftChannel(invalidUpdate)).status, 400);
    auto invalidDelete = deleteChannel;
    invalidDelete.headers.remove(QStringLiteral("x-csrf-token"));
    QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 403);
    invalidDelete = deleteChannel;
    invalidDelete.headers[QStringLiteral("origin")] = QStringLiteral("https://untrusted.example");
    QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 403);
    invalidDelete = deleteChannel;
    invalidDelete.headers.remove(QStringLiteral("cookie"));
    QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 401);
    invalidDelete = deleteChannel;
    invalidDelete.query = QStringLiteral("approved=true");
    QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 400);
    for (const auto &invalidVersion : {QJsonValue(1), QJsonValue(QStringLiteral("01")),
            QJsonValue(QStringLiteral("18446744073709551616")), QJsonValue(QStringLiteral("18446744073709551615"))}) {
        invalidDelete = deleteChannel;
        auto body = deleteBody;
        body[QStringLiteral("expectedRevisionRowVersion")] = invalidVersion;
        invalidDelete.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 400);
    }
    auto staleDeleteBody = deleteBody;
    for (const auto &key : {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("expectedChannelRowVersion")}) {
        staleDeleteBody = deleteBody;
        staleDeleteBody[key] = QStringLiteral("2");
        invalidDelete = deleteChannel;
        invalidDelete.body = QJsonDocument(staleDeleteBody).toJson(QJsonDocument::Compact);
        QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 409);
    }
    for (const auto &id : {QStringLiteral("referenced"), QStringLiteral("missing"), QStringLiteral("unknown")}) {
        invalidDelete = deleteChannel;
        auto body = deleteBody;
        body[QStringLiteral("channelId")] = id;
        invalidDelete.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        const auto response = waitFor(api.deleteDraftChannel(invalidDelete));
        QCOMPARE(response.status, id == u"referenced" ? 409 : id == u"missing" ? 404 : 503);
        if (id == u"referenced") QCOMPARE(QJsonDocument::fromJson(response.body).object().value(QStringLiteral("code")),
            QJsonValue(QStringLiteral("DRAFT_CHANNEL_REFERENCED")));
    }
    invalidDelete = deleteChannel;
    auto wrongScopeBody = deleteBody;
    wrongScopeBody[QStringLiteral("projectId")] = QStringLiteral("project-other");
    invalidDelete.body = QJsonDocument(wrongScopeBody).toJson(QJsonDocument::Compact);
    const int callsBeforeDeniedDelete = channels->load();
    QCOMPARE(waitFor(api.deleteDraftChannel(invalidDelete)).status, 403);
    binding.permissions.remove(QStringLiteral("channel.edit"));
    backendState->authorization.bindings[0] = binding;
    QCOMPARE(waitFor(api.deleteDraftChannel(deleteChannel)).status, 403);
    QCOMPARE(channels->load(), callsBeforeDeniedDelete);
    binding.permissions.insert(QStringLiteral("channel.edit"));
    backendState->authorization.bindings[0] = binding;
    const auto deletedChannel = waitFor(api.deleteDraftChannel(deleteChannel));
    QCOMPARE(deletedChannel.status, 200);
    const auto deletedBody = QJsonDocument::fromJson(deletedChannel.body).object();
    QCOMPARE(deletedBody.value(QStringLiteral("deleted")), QJsonValue(true));
    QCOMPARE(deletedBody.value(QStringLiteral("revisionRowVersion")), QJsonValue(QStringLiteral("2")));
    QCOMPARE(waitFor(api.draftChannel(findChannel)).status, 200);
    QCOMPARE(waitFor(api.draftChannelRevision(channelRevision)).status, 200);
    findChannel.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new&channelId=missing");
    QCOMPARE(waitFor(api.draftChannel(findChannel)).status, 404);
    findChannel.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new&channelId=channel-new");
    auto createPoint = request(QStringLiteral("POST"),
        QStringLiteral("/api/v1/draft-points"));
    createPoint.headers = save.headers;
    const QJsonObject pointPolicy{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("onValueChange"), true},
        {QStringLiteral("onQualityChange"), true},
        {QStringLiteral("periodicMillis"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("maximumGapMillis"), QJsonValue(QJsonValue::Null)},
        {QStringLiteral("floatDeadband"), 0}};
    QJsonObject pointBody{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("revisionId"), QStringLiteral("revision-new")},
        {QStringLiteral("pointId"), QStringLiteral("point-new")},
        {QStringLiteral("type"), QStringLiteral("single_point")},
        {QStringLiteral("name"), QStringLiteral("点位")},
        {QStringLiteral("unit"), QStringLiteral("")},
        {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("2")},
        {QStringLiteral("iec104Inputs"), QJsonArray{QJsonObject{
            {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
            {QStringLiteral("channelId"), QStringLiteral("channel-new")},
            {QStringLiteral("ioa"), 1}, {QStringLiteral("typeId"), 1},
            {QStringLiteral("enabled"), false}}}},
        {QStringLiteral("historyPolicy"), pointPolicy}};
    createPoint.body = QJsonDocument(pointBody).toJson(QJsonDocument::Compact);
    auto findPoint = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/draft-points"));
    findPoint.headers.insert(QStringLiteral("cookie"), cookieValue);
    findPoint.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new&pointId=point-new");
    auto pointRevision = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/draft-points/revision"));
    pointRevision.headers.insert(QStringLiteral("cookie"), cookieValue);
    pointRevision.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new");
    QCOMPARE(waitFor(api.createDraftPoint(createPoint)).status, 403);
    QCOMPARE(waitFor(api.draftPoint(findPoint)).status, 403);
    QCOMPARE(waitFor(api.draftPointRevision(pointRevision)).status, 403);
    auto listPoints = pointRevision;
    listPoints.path = QStringLiteral("/api/v1/draft-points/list");
    QCOMPARE(waitFor(api.draftPointList(listPoints)).status, 403);
    auto updatePoint = createPoint;
    updatePoint.method = QStringLiteral("PUT");
    auto updatePointBody = QJsonDocument::fromJson(createPoint.body).object();
    updatePointBody.insert(QStringLiteral("expectedPointRowVersion"), QStringLiteral("1"));
    updatePoint.body = QJsonDocument(updatePointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(updatePoint)).status, 403);
    auto deletePoint=request(QStringLiteral("DELETE"),QStringLiteral("/api/v1/draft-points"));deletePoint.headers=save.headers;
    QJsonObject pointDeleteBody{{"schemaVersion","1"},{"projectId","project-1"},{"revisionId","revision-new"},{"pointId","point-new"},{"expectedRevisionRowVersion","2"},{"expectedPointRowVersion","1"}};
    deletePoint.body=QJsonDocument(pointDeleteBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.deleteDraftPoint(deletePoint)).status,403);
    binding.permissions.insert(QStringLiteral("point.edit"));
    backendState->authorization.bindings[0] = binding;
    auto invalidDeletePoint=deletePoint;auto invalidDeleteBody=pointDeleteBody;invalidDeleteBody["extra"]=true;invalidDeletePoint.body=QJsonDocument(invalidDeleteBody).toJson(QJsonDocument::Compact);QCOMPARE(waitFor(api.deleteDraftPoint(invalidDeletePoint)).status,400);
    auto noDeleteCsrf=deletePoint;noDeleteCsrf.headers.remove(QStringLiteral("x-csrf-token"));QCOMPARE(waitFor(api.deleteDraftPoint(noDeleteCsrf)).status,403);
    invalidDeleteBody=pointDeleteBody;invalidDeleteBody["expectedPointRowVersion"]="0";invalidDeletePoint.body=QJsonDocument(invalidDeleteBody).toJson(QJsonDocument::Compact);QCOMPARE(waitFor(api.deleteDraftPoint(invalidDeletePoint)).status,400);
    invalidDeleteBody=pointDeleteBody;invalidDeleteBody["pointId"]="referenced";invalidDeletePoint.body=QJsonDocument(invalidDeleteBody).toJson(QJsonDocument::Compact);auto referencedPoint=waitFor(api.deleteDraftPoint(invalidDeletePoint));QCOMPARE(referencedPoint.status,409);QCOMPARE(QJsonDocument::fromJson(referencedPoint.body).object()["code"],QJsonValue("DRAFT_POINT_REFERENCED"));
    invalidDeleteBody["pointId"]="unknown";invalidDeletePoint.body=QJsonDocument(invalidDeleteBody).toJson(QJsonDocument::Compact);QCOMPARE(waitFor(api.deleteDraftPoint(invalidDeletePoint)).status,503);
    const auto removedPoint=waitFor(api.deleteDraftPoint(deletePoint));QCOMPARE(removedPoint.status,200);const auto removedPointBody=QJsonDocument::fromJson(removedPoint.body).object();QCOMPARE(removedPointBody["pointId"],QJsonValue("point-new"));QCOMPARE(removedPointBody["revisionRowVersion"],QJsonValue("3"));QCOMPARE(removedPointBody["deleted"],QJsonValue(true));
    pointBody.insert(QStringLiteral("approved"), true);
    auto bypassPoint = createPoint;
    bypassPoint.body = QJsonDocument(pointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftPoint(bypassPoint)).status, 400);
    pointBody.remove(QStringLiteral("approved"));
    pointBody.insert(QStringLiteral("type"), QStringLiteral("counter"));
    auto wrongType = createPoint;
    wrongType.body = QJsonDocument(pointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftPoint(wrongType)).status, 400);
    pointBody.insert(QStringLiteral("type"), QStringLiteral("single_point"));
    pointBody.insert(QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("1"));
    auto stalePoint = createPoint;
    stalePoint.body = QJsonDocument(pointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftPoint(stalePoint)).status, 409);
    const auto createdPoint = waitFor(api.createDraftPoint(createPoint));
    QCOMPARE(createdPoint.status, 201);
    const auto createdPointPayload = QJsonDocument::fromJson(createdPoint.body).object();
    QCOMPARE(createdPointPayload.value(QStringLiteral("pointId")),
             QJsonValue(QStringLiteral("point-new")));
    QVERIFY(createdPointPayload.value(QStringLiteral("historyPolicy")).isObject());
    QCOMPARE(waitFor(api.draftPoint(findPoint)).status, 200);
    QCOMPARE(waitFor(api.draftPointRevision(pointRevision)).status, 200);
    const auto pointPage = waitFor(api.draftPointList(listPoints));
    QCOMPARE(pointPage.status, 200);
    const auto pointPageBody = QJsonDocument::fromJson(pointPage.body).object();
    QCOMPARE(pointPageBody.value(QStringLiteral("revisionRowVersion")), QJsonValue(QStringLiteral("2")));
    const auto pointPageItems = pointPageBody.value(QStringLiteral("points")).toArray();
    QCOMPARE(pointPageItems.size(), 1);
    QCOMPARE(pointPageItems.at(0).toObject().value(QStringLiteral("pointId")), QJsonValue(QStringLiteral("point-new")));
    QVERIFY(!pointPageItems.at(0).toObject().contains(QStringLiteral("projectId")));
    QVERIFY(pointPageBody.value(QStringLiteral("nextAfterPointId")).isNull());
    for (const auto &target : {QStringLiteral("1"), QStringLiteral("last"), QStringLiteral("999")}) {
        auto numbered = listPoints;numbered.query += QStringLiteral("&page=") + target + QStringLiteral("&limit=20&expectedRevisionRowVersion=2");
        const auto response = waitFor(api.draftPointList(numbered));QCOMPARE(response.status,200);
        const auto body = QJsonDocument::fromJson(response.body).object();
        QCOMPARE(body["totalCount"],QJsonValue(1));QCOMPARE(body["totalPages"],QJsonValue(1));QCOMPARE(body["pageNumber"],QJsonValue(1));QCOMPARE(body["pageSize"],QJsonValue(20));QVERIFY(body["afterPointId"].isNull());
    }
    auto staleNumbered = listPoints;staleNumbered.query += QStringLiteral("&page=last&expectedRevisionRowVersion=1");QCOMPARE(waitFor(api.draftPointList(staleNumbered)).status,409);
    auto emptyNumbered = listPoints;emptyNumbered.query += QStringLiteral("&page=last&text=not-found");
    const auto emptyPage = QJsonDocument::fromJson(waitFor(api.draftPointList(emptyNumbered)).body).object();QCOMPARE(emptyPage["totalCount"],QJsonValue(0));QCOMPARE(emptyPage["totalPages"],QJsonValue(1));
    for (const auto &suffix : {QStringLiteral("&page=0"),QStringLiteral("&page=-1"),QStringLiteral("&page=01"),QStringLiteral("&page=2147483648"),QStringLiteral("&page=1&page=2"),QStringLiteral("&page=last&afterPointId=point-new"),QStringLiteral("&page=1&expectedRevisionRowVersion=0"),QStringLiteral("&expectedRevisionRowVersion=18446744073709551616")}) {
        auto invalid = listPoints;invalid.query += suffix;QCOMPARE(waitFor(api.draftPointList(invalid)).status,400);
    }
    auto filteredPoints = listPoints;
    filteredPoints.query += QStringLiteral("&channelId=channel-new&limit=1");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.draftPointList(filteredPoints)).body)
        .object().value(QStringLiteral("points")).toArray().size(), 1); // 禁用引用仍可见。
    filteredPoints.query = listPoints.query + QStringLiteral("&channelId=missing");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.draftPointList(filteredPoints)).body)
        .object().value(QStringLiteral("points")).toArray().size(), 0);
    filteredPoints.query = listPoints.query + QStringLiteral("&afterPointId=point-new");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.draftPointList(filteredPoints)).body)
        .object().value(QStringLiteral("points")).toArray().size(), 0);
    filteredPoints.query = listPoints.query + QStringLiteral("&text=point-new&channelId=channel-new");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.draftPointList(filteredPoints)).body)
        .object().value(QStringLiteral("points")).toArray().size(), 1);
    filteredPoints.query = listPoints.query + QStringLiteral("&text=not-found");
    QCOMPARE(QJsonDocument::fromJson(waitFor(api.draftPointList(filteredPoints)).body)
        .object().value(QStringLiteral("points")).toArray().size(), 0);
    auto invalidPointList = listPoints;
    for (const auto &suffix : {QStringLiteral("&projectId=project-1"), QStringLiteral("&limit=101"),
            QStringLiteral("&limit=01"), QStringLiteral("&limit=0"), QStringLiteral("&channelId="),
            QStringLiteral("&channelId=channel-new&channelId=channel-new"),
            QStringLiteral("&afterPointId="), QStringLiteral("&text="), QStringLiteral("&text=%00"),
            QStringLiteral("&text=a&text=b"), QStringLiteral("&approved=true")}) {
        invalidPointList.query = listPoints.query + suffix;
        QCOMPARE(waitFor(api.draftPointList(invalidPointList)).status, 400);
    }
    invalidPointList = listPoints;
    invalidPointList.body = QByteArrayLiteral("{}");
    QCOMPARE(waitFor(api.draftPointList(invalidPointList)).status, 400);
    for (const auto &revision : {QStringLiteral("missing"), QStringLiteral("raced")}) {
        invalidPointList = listPoints;
        invalidPointList.query = QStringLiteral("projectId=project-1&revisionId=") + revision;
        QCOMPARE(waitFor(api.draftPointList(invalidPointList)).status, revision == u"missing" ? 404 : 409);
    }
    auto invalidPointUpdate = updatePoint;
    invalidPointUpdate.headers.remove(QStringLiteral("x-csrf-token"));
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 403);
    invalidPointUpdate = updatePoint;
    invalidPointUpdate.headers[QStringLiteral("origin")] = QStringLiteral("https://untrusted.example");
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 403);
    invalidPointUpdate = updatePoint;
    invalidPointUpdate.headers.remove(QStringLiteral("cookie"));
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 401);
    invalidPointList = listPoints;
    invalidPointList.headers.remove(QStringLiteral("cookie"));
    QCOMPARE(waitFor(api.draftPointList(invalidPointList)).status, 401);
    for (const auto &key : {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("expectedPointRowVersion")}) {
        auto body = updatePointBody;
        body[key] = key == u"expectedRevisionRowVersion" ? QStringLiteral("1") : QStringLiteral("2");
        invalidPointUpdate = updatePoint;
        invalidPointUpdate.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 409);
        for (const auto &version : {QJsonValue(1), QJsonValue(QStringLiteral("0")), QJsonValue(QStringLiteral("01")),
                QJsonValue(QStringLiteral("18446744073709551616")), QJsonValue(QStringLiteral("18446744073709551615"))}) {
            body[key] = version;
            invalidPointUpdate.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
            QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 400);
        }
    }
    QCOMPARE(waitFor(api.updateDraftPoint(updatePoint)).status, 200);
    const auto pointUpdated = QJsonDocument::fromJson(waitFor(api.updateDraftPoint(updatePoint)).body).object();
    QCOMPARE(pointUpdated.value(QStringLiteral("rowVersion")), QJsonValue(QStringLiteral("2")));
    auto semanticsBody=updatePointBody;
    semanticsBody[QStringLiteral("name")]=QStringLiteral("语义标志测试");
    auto semanticsUpdate=updatePoint;
    semanticsUpdate.body=QJsonDocument(semanticsBody).toJson(QJsonDocument::Compact);
    const auto omitted=waitFor(api.updateDraftPoint(semanticsUpdate));
    QCOMPARE(omitted.status,200);
    QCOMPARE(QJsonDocument::fromJson(omitted.body).object().value(QStringLiteral("stateSemantics")).toObject().value(QStringLiteral("trueText")).toString(),QStringLiteral("旧一"));
    semanticsBody[QStringLiteral("stateSemantics")]=QJsonValue(QJsonValue::Null);
    semanticsUpdate.body=QJsonDocument(semanticsBody).toJson(QJsonDocument::Compact);
    const auto cleared=waitFor(api.updateDraftPoint(semanticsUpdate));
    QCOMPARE(cleared.status,200);
    QVERIFY(QJsonDocument::fromJson(cleared.body).object().value(QStringLiteral("stateSemantics")).isNull());
    semanticsBody[QStringLiteral("stateSemantics")]=QJsonObject{{QStringLiteral("schemaVersion"),1},{QStringLiteral("falseText"),QStringLiteral("未断线")},{QStringLiteral("trueText"),QStringLiteral("断线")}};
    semanticsUpdate.body=QJsonDocument(semanticsBody).toJson(QJsonDocument::Compact);
    const auto supplied=waitFor(api.updateDraftPoint(semanticsUpdate));
    QCOMPARE(supplied.status,200);
    const auto returnedSemantics=QJsonDocument::fromJson(supplied.body).object().value(QStringLiteral("stateSemantics")).toObject();
    QCOMPARE(returnedSemantics.value(QStringLiteral("falseText")).toString(),QStringLiteral("未断线"));
    QCOMPARE(returnedSemantics.value(QStringLiteral("trueText")).toString(),QStringLiteral("断线"));
    QCOMPARE(returnedSemantics.value(QStringLiteral("origin")).toString(),QStringLiteral("manual"));
    auto doubleBody=updatePointBody;doubleBody["type"]="double_point";
    auto doubleInputs=doubleBody["iec104Inputs"].toArray();auto doubleInput=doubleInputs[0].toObject();doubleInput["typeId"]=3;doubleInputs[0]=doubleInput;doubleBody["iec104Inputs"]=doubleInputs;
    doubleBody["stateSemantics"]=QJsonObject{{"schemaVersion",2},{"openValue","on"},{"closedValue","off"},{"origin","manual"}};
    auto doubleRequest=updatePoint;doubleRequest.body=QJsonDocument(doubleBody).toJson(QJsonDocument::Compact);
    const auto doubleResponse=waitFor(api.updateDraftPoint(doubleRequest));QCOMPARE(doubleResponse.status,200);
    QCOMPARE(QJsonDocument::fromJson(doubleResponse.body).object()["stateSemantics"].toObject()["openValue"].toString(),QString("on"));
    doubleBody["stateSemantics"]=QJsonObject{{"schemaVersion",2},{"openValue","intermediate"},{"closedValue","off"},{"origin","manual"}};
    doubleRequest.body=QJsonDocument(doubleBody).toJson(QJsonDocument::Compact);QCOMPARE(waitFor(api.updateDraftPoint(doubleRequest)).status,400);
    semanticsBody[QStringLiteral("stateSemantics")]=QJsonObject{{QStringLiteral("schemaVersion"),1},{QStringLiteral("falseText"),QStringLiteral(" ")},{QStringLiteral("trueText"),QStringLiteral("断线")}};
    semanticsUpdate.body=QJsonDocument(semanticsBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(semanticsUpdate)).status,400);
    auto emptyInputsBody = updatePointBody;
    emptyInputsBody[QStringLiteral("iec104Inputs")] = QJsonArray{};
    auto eventsPolicy = pointPolicy;
    eventsPolicy[QStringLiteral("inputSource")] = QStringLiteral("events");
    eventsPolicy[QStringLiteral("periodicMillis")] = 1000;
    eventsPolicy[QStringLiteral("maximumGapMillis")] = 2000;
    emptyInputsBody[QStringLiteral("historyPolicy")] = eventsPolicy;
    invalidPointUpdate = updatePoint;
    invalidPointUpdate.body = QJsonDocument(emptyInputsBody).toJson(QJsonDocument::Compact);
    const auto removedInputs = waitFor(api.updateDraftPoint(invalidPointUpdate));
    QCOMPARE(removedInputs.status, 200);
    const auto removedInputsBody = QJsonDocument::fromJson(removedInputs.body).object();
    QCOMPARE(removedInputsBody.value(QStringLiteral("iec104Inputs")).toArray().size(), 0);
    QCOMPARE(removedInputsBody.value(QStringLiteral("historyPolicy")), QJsonValue(eventsPolicy));
    for (const auto &type : {QStringLiteral("single_point"), QStringLiteral("double_point"), QStringLiteral("analog"),
            QStringLiteral("counter"), QStringLiteral("enumeration"), QStringLiteral("text")}) {
        auto body = updatePointBody;
        body[QStringLiteral("type")] = type;
        body[QStringLiteral("iec104Inputs")] = QJsonArray{};
        invalidPointUpdate.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        const auto response = waitFor(api.updateDraftPoint(invalidPointUpdate));
        QCOMPARE(response.status, 200); // HTTP 接受已有类型，是否与旧类型相同由操作层核验。
        QCOMPARE(QJsonDocument::fromJson(response.body).object().value(QStringLiteral("type")), QJsonValue(type));
    }
    auto invalidPointBody = updatePointBody;
    invalidPointBody.remove(QStringLiteral("expectedPointRowVersion"));
    invalidPointUpdate.body = QJsonDocument(invalidPointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 400);
    invalidPointBody = updatePointBody;
    invalidPointBody[QStringLiteral("approved")] = true;
    invalidPointUpdate.body = QJsonDocument(invalidPointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 400);
    invalidPointBody = updatePointBody;
    invalidPointBody[QStringLiteral("type")] = QStringLiteral("boolean");
    invalidPointUpdate.body = QJsonDocument(invalidPointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 400);
    invalidPointBody = updatePointBody;
    auto excessiveInputs = invalidPointBody.value(QStringLiteral("iec104Inputs")).toArray();
    const auto originalInput = excessiveInputs.at(0);
    while (excessiveInputs.size() <= 16) excessiveInputs.append(originalInput);
    invalidPointBody[QStringLiteral("iec104Inputs")] = excessiveInputs;
    invalidPointUpdate.body = QJsonDocument(invalidPointBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 400);
    auto invalidPointCreate = createPoint;
    emptyInputsBody.remove(QStringLiteral("expectedPointRowVersion"));
    invalidPointCreate.body = QJsonDocument(emptyInputsBody).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.createDraftPoint(invalidPointCreate)).status, 400);
    auto largeVersions = updatePointBody;
    largeVersions[QStringLiteral("expectedRevisionRowVersion")] = QStringLiteral("9007199254740993");
    largeVersions[QStringLiteral("expectedPointRowVersion")] = QStringLiteral("9007199254740995");
    invalidPointUpdate.body = QJsonDocument(largeVersions).toJson(QJsonDocument::Compact);
    const auto largeVersionResponse = waitFor(api.updateDraftPoint(invalidPointUpdate));
    QCOMPARE(largeVersionResponse.status, 200);
    QCOMPARE(QJsonDocument::fromJson(largeVersionResponse.body).object().value(QStringLiteral("rowVersion")),
        QJsonValue(QStringLiteral("9007199254740996")));
    for (const auto &id : {QStringLiteral("missing"), QStringLiteral("unknown")}) {
        auto body = updatePointBody;
        body[QStringLiteral("pointId")] = id;
        invalidPointUpdate.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, id == u"missing" ? 404 : 503);
    }
    auto wrongPointScope = updatePointBody;
    wrongPointScope[QStringLiteral("projectId")] = QStringLiteral("project-other");
    invalidPointUpdate.body = QJsonDocument(wrongPointScope).toJson(QJsonDocument::Compact);
    QCOMPARE(waitFor(api.updateDraftPoint(invalidPointUpdate)).status, 403);
    invalidPointList = listPoints;
    invalidPointList.query = QStringLiteral("projectId=project-other&revisionId=revision-new");
    QCOMPARE(waitFor(api.draftPointList(invalidPointList)).status, 403);
    findPoint.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new&pointId=missing");
    QCOMPARE(waitFor(api.draftPoint(findPoint)).status, 404);
    findPoint.query = QStringLiteral(
        "projectId=project-1&revisionId=revision-new&pointId=point-new");
    // Editing alone must not disclose a task ID; publish permission for this
    // exact project is re-read after the artifact worker reports the conflict.
    auto blockedArtifact = save;
    auto blockedBody = QJsonDocument::fromJson(save.body).object();
    blockedBody.insert(QStringLiteral("nodeId"), QStringLiteral("node-unsettled"));
    blockedArtifact.body = QJsonDocument(blockedBody).toJson(QJsonDocument::Compact);
    const int sessionReadsBeforeConflict = backendState->currentSessionCalls.load();
    const auto editorConflict = waitFor(api.saveDraftArtifact(blockedArtifact));
    QCOMPARE(editorConflict.status, 409);
    const auto editorPayload = QJsonDocument::fromJson(editorConflict.body).object();
    QCOMPARE(editorPayload.value(QStringLiteral("code")), QJsonValue(QStringLiteral("NODE_ARTIFACT_PUBLICATION_UNSETTLED")));
    QVERIFY(!editorPayload.contains(QStringLiteral("relatedPublicationId")));
    QVERIFY(backendState->currentSessionCalls.load() >= sessionReadsBeforeConflict + 2);
    binding.permissions.insert(QStringLiteral("project.publish"));
    backendState->authorization.bindings[0] = binding;
    const auto publisherConflict = waitFor(api.saveDraftArtifact(blockedArtifact));
    QCOMPARE(publisherConflict.status, 409);
    QCOMPARE(QJsonDocument::fromJson(publisherConflict.body).object().value(QStringLiteral("relatedPublicationId")),
             QJsonValue(QStringLiteral("publication-1")));
    // The second lookup observes revocation after editing was authorized.
    backendState->revokePublishOnCurrentSessionCall = backendState->currentSessionCalls.load() + 2;
    const auto revokedConflict = waitFor(api.saveDraftArtifact(blockedArtifact));
    QCOMPARE(revokedConflict.status, 409);
    QVERIFY(!QJsonDocument::fromJson(revokedConflict.body).object().contains(QStringLiteral("relatedPublicationId")));
    blockedBody.insert(QStringLiteral("projectId"), QStringLiteral("project-2"));
    blockedArtifact.body = QJsonDocument(blockedBody).toJson(QJsonDocument::Compact);
    const auto otherConflict = waitFor(api.saveDraftArtifact(blockedArtifact));
    QCOMPARE(otherConflict.status, 403);
    QVERIFY(!QJsonDocument::fromJson(otherConflict.body).object().contains(QStringLiteral("relatedPublicationId")));
    backendState->authorization.bindings.clear();
    QCOMPARE(waitFor(api.draftRevision(findDraft)).status, 403);
    QCOMPARE(waitFor(api.draftChannel(findChannel)).status, 403);
    QCOMPARE(waitFor(api.draftChannelRevision(channelRevision)).status, 403);
    QCOMPARE(waitFor(api.createDraftChannel(createChannel)).status, 403);
    QCOMPARE(waitFor(api.draftPoint(findPoint)).status, 403);
    QCOMPARE(waitFor(api.draftPointRevision(pointRevision)).status, 403);
    QCOMPARE(waitFor(api.createDraftPoint(createPoint)).status, 403);
    QCOMPARE(waitFor(api.updateDraftPoint(updatePoint)).status, 403);
    QCOMPARE(waitFor(api.draftPointList(listPoints)).status, 403);
    QCOMPARE(waitFor(api.deleteDraftChannel(deleteChannel)).status, 403);
    QCOMPARE(channels->load(), callsBeforeDeniedDelete + 1);
    QCOMPARE(waitFor(api.saveDraftArtifact(save)).status, 403);
    QCOMPARE(writes->load(), 5);
    QCOMPARE(waitFor(api.createDraftRevision(createDraft)).status, 403);
    QCOMPARE(creates->load(), 2);
    QCOMPARE(drafts.metrics().queued, qsizetype{0});
    QVERIFY(drafts.stop());
    QVERIFY(identities.stop());
}

void TestAuthenticationHttpApi::historyTrendsAuthorizeEntirePointSetBeforeReading()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued.has_value());
    backendState->issued = *issued;
    std::atomic_int reads{0};
    std::atomic_bool failSecond{false};
    std::atomic_int rowMode{0};
    std::atomic_int requestedLimit{0};
    app::HistoryQueryHttpApi api(worker, [&](const app::HistoryQuery &query)
        -> persistence::DbResult<QVector<history::HistorySample>> {
        ++reads;
        requestedLimit = static_cast<int>(query.limit);
        if (failSecond.load() && query.pointId == QStringLiteral("point-2"))
            return persistence::DbResult<QVector<history::HistorySample>>::failure({
                persistence::DbErrorCode::Unavailable, {}, {}, false});
        history::HistorySample sample;
        sample.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
            QStringLiteral("instance-1"), QStringLiteral("revision-1"),
            QStringLiteral("stream-1")};
        sample.sessionEpoch = 1;
        sample.sequence = 1;
        sample.point.pointId = query.pointId;
        sample.point.bindingId = QStringLiteral("binding-1");
        sample.point.channelId = QStringLiteral("channel-1");
        sample.point.value = qint64{9007199254740993LL};
        sample.point.receivedTime = {11, 0};
        if (rowMode == 0)
            return persistence::DbResult<QVector<history::HistorySample>>::success({sample});
        QVector<history::HistorySample> rows;
        const int count = rowMode == 1 ? 2 : 1000;
        rows.reserve(count);
        for (int i = 0; i < count; ++i) {
            auto item = sample;
            item.sequence = static_cast<quint64>(i + 1);
            item.point.receivedTime.nanos = static_cast<quint32>(i);
            item.point.value = qint64{9007199254740993LL} + i;
            rows.push_back(std::move(item));
        }
        return persistence::DbResult<QVector<history::HistorySample>>::success(std::move(rows));
    });
    const auto await = [](QFuture<transport::HttpResponse> future) {
        QFutureWatcher<transport::HttpResponse> watcher;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&watcher, &QFutureWatcherBase::finished,
                         &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        watcher.setFuture(future);
        timeout.start(5000);
        if (!watcher.isFinished()) loop.exec();
        return watcher.isFinished() ? watcher.result() : transport::HttpResponse{503};
    };
    auto query = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/history/trends"));
    query.query = QStringLiteral("projectId=project-1&pointIds=point-1%2Cpoint-2&"
        "fromSeconds=10&fromNanos=0&throughSeconds=12&throughNanos=0&maxSamples=2");
    query.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName() + '='
        + issued->rawToken.toLatin1()));
    QCOMPARE(await(api.trends(query)).status, 403);
    QCOMPARE(reads.load(), 0);
    identity::RoleBinding first;
    first.subjectId = backendState->user.userId;
    first.roleId = QStringLiteral("operator");
    first.projectId = QStringLiteral("project-1");
    first.scopeType = identity::ScopeType::Point;
    first.scopeId = QStringLiteral("point-1");
    first.permissions.insert(QStringLiteral("history.read"));
    backendState->authorization.bindings.append(first);
    QCOMPARE(await(api.trends(query)).status, 403);
    QCOMPARE(reads.load(), 0);
    auto second = first;
    second.scopeId = QStringLiteral("point-2");
    second.permissions.clear();
    second.permissions.insert(QStringLiteral("point.read"));
    backendState->authorization.bindings.append(second);
    QCOMPARE(await(api.trends(query)).status, 403);
    QCOMPARE(reads.load(), 0);
    backendState->authorization.bindings.last().permissions.clear();
    backendState->authorization.bindings.last().permissions.insert(
        QStringLiteral("history.read"));
    const auto allowed = await(api.trends(query));
    QCOMPARE(allowed.status, 200);
    const auto payload = QJsonDocument::fromJson(allowed.body).object();
    QCOMPARE(payload.value(QStringLiteral("limitPerPoint")), QJsonValue(1));
    const auto series = payload.value(QStringLiteral("series")).toArray();
    QCOMPARE(series.size(), 2);
    QCOMPARE(series.at(0).toObject().value(QStringLiteral("pointId")),
             QJsonValue(QStringLiteral("point-1")));
    QCOMPARE(series.at(1).toObject().value(QStringLiteral("pointId")),
             QJsonValue(QStringLiteral("point-2")));
    QCOMPARE(series.at(1).toObject().value(QStringLiteral("samples")).toArray()
                 .first().toObject().value(QStringLiteral("point")).toObject()
                 .value(QStringLiteral("value")).toObject().value(QStringLiteral("value")),
             QJsonValue(QStringLiteral("9007199254740993")));
    QCOMPARE(reads.load(), 2);
    auto reduced = query;
    reduced.query += QStringLiteral("&sampling=preserveBreaks");
    const auto reducedOk = await(api.trends(reduced));
    QCOMPARE(reducedOk.status, 200);
    const auto reducedPayload = QJsonDocument::fromJson(reducedOk.body).object();
    QCOMPARE(reducedPayload.value(QStringLiteral("sampling")),
             QJsonValue(QStringLiteral("preserveBreaks")));
    QCOMPARE(reducedPayload.value(QStringLiteral("series")).toArray().first()
                 .toObject().value(QStringLiteral("scannedCount")), QJsonValue(1));
    QCOMPARE(requestedLimit.load(), 1000);
    rowMode = 1;
    QCOMPARE(await(api.trends(reduced)).status, 422);
    rowMode = 2;
    QCOMPARE(await(api.trends(reduced)).status, 409);
    rowMode = 0;
    auto invalidSampling = reduced;
    invalidSampling.query.replace(QStringLiteral("sampling=preserveBreaks"),
                                  QStringLiteral("sampling=unknown"));
    QCOMPARE(await(api.trends(invalidSampling)).status, 400);
    QCOMPARE(reads.load(), 6);
    failSecond = true;
    const auto failed = await(api.trends(query));
    QCOMPARE(failed.status, 503);
    QVERIFY(!failed.body.contains("point-1"));
    QCOMPARE(reads.load(), 8);
    auto invalid = query;
    invalid.query.replace(QStringLiteral("point-1%2Cpoint-2"),
                          QStringLiteral("point-1%2Cpoint-1"));
    QCOMPARE(await(api.trends(invalid)).status, 400);
    invalid = query;
    invalid.query.replace(QStringLiteral("maxSamples=2"),
                          QStringLiteral("maxSamples=1"));
    QCOMPARE(await(api.trends(invalid)).status, 400);
    backendState->authorization.bindings.removeLast();
    QCOMPARE(await(api.trends(query)).status, 403);
    QCOMPARE(reads.load(), 8);
    api.stop();
    QVERIFY(worker.stop());
}

void TestAuthenticationHttpApi::historyQueryRequiresCurrentPointScopeAndPreservesSamples()
{
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    backendState->loggedIn = true;
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued.has_value());
    backendState->issued = *issued;
    std::atomic_int reads{0};
    std::atomic_bool offMainThread{false};
    std::atomic_bool wrongProject{false};
    app::HistoryQueryHttpApi api(worker, [&](const app::HistoryQuery &query)
        -> persistence::DbResult<QVector<history::HistorySample>> {
        ++reads;
        offMainThread = QThread::currentThread() != api.thread();
        if (query.projectId != QStringLiteral("project-1")
            || query.pointId != QStringLiteral("point-1") || query.limit != 2)
            return persistence::DbResult<QVector<history::HistorySample>>::failure({
                persistence::DbErrorCode::InvalidData, {}, {}, false});
        QVector<history::HistorySample> samples;
        for (int i = 0; i < 2; ++i) {
            history::HistorySample sample;
            sample.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                QStringLiteral("stream-1")};
            if (wrongProject.load())
                sample.identity.projectId = QStringLiteral("project-2");
            sample.sessionEpoch = 9007199254740993ULL;
            sample.sequence = static_cast<quint64>(i + 1);
            sample.point.pointId = QStringLiteral("point-1");
            sample.point.bindingId = QStringLiteral("binding-1");
            sample.point.channelId = QStringLiteral("channel-1");
            sample.point.sourceGeneration = 4;
            sample.point.value = quint64{9007199254740993ULL};
            sample.point.quality.validity = realtime::Validity::Suspect;
            sample.point.sourceTime = realtime::SourceInstant{{10, 5},
                realtime::TimePrecision::Nanosecond, false};
            sample.point.receivedTime = {11, 0};
            samples.push_back(std::move(sample));
        }
        if (query.after) {
            if (query.after->receivedTime.seconds != 11
                || query.after->receivedTime.nanos != 0
                || query.after->sequence != 1
                || query.after->sessionEpoch != 9007199254740993ULL)
                return persistence::DbResult<QVector<history::HistorySample>>::failure({
                    persistence::DbErrorCode::InvalidData, {}, {}, false});
            samples.removeFirst();
        }
        return persistence::DbResult<QVector<history::HistorySample>>::success(
            std::move(samples));
    });
    const auto await = [](QFuture<transport::HttpResponse> future) {
        QFutureWatcher<transport::HttpResponse> watcher;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&watcher, &QFutureWatcherBase::finished,
                         &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        watcher.setFuture(future);
        timeout.start(5000);
        if (!watcher.isFinished()) loop.exec();
        return watcher.isFinished() ? watcher.result() : transport::HttpResponse{503};
    };
    auto requestValue = request(QStringLiteral("GET"),
        QStringLiteral("/api/v1/history/points"));
    requestValue.query = QStringLiteral("projectId=project-1&pointId=point-1&"
        "fromSeconds=10&fromNanos=0&throughSeconds=12&throughNanos=0&limit=1");
    requestValue.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName() + '='
        + issued->rawToken.toLatin1()));
    QCOMPARE(await(api.query(requestValue)).status, 403);
    QCOMPARE(reads.load(), 0);
    identity::RoleBinding binding;
    binding.subjectId = backendState->user.userId;
    binding.roleId = QStringLiteral("operator");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Point;
    binding.scopeId = QStringLiteral("point-2");
    binding.permissions.insert(QStringLiteral("history.read"));
    backendState->authorization.bindings.append(binding);
    QCOMPARE(await(api.query(requestValue)).status, 403);
    QCOMPARE(reads.load(), 0);
    backendState->authorization.bindings.last().scopeId = QStringLiteral("point-1");
    const auto allowed = await(api.query(requestValue));
    QCOMPARE(allowed.status, 200);
    QVERIFY(offMainThread.load());
    QCOMPARE(reads.load(), 1);
    const auto payload = QJsonDocument::fromJson(allowed.body).object();
    QCOMPARE(payload.value(QStringLiteral("truncated")), QJsonValue(true));
    const auto nextAfter = payload.value(QStringLiteral("nextAfter")).toObject();
    QCOMPARE(nextAfter.value(QStringLiteral("seconds")).toString(),
             QStringLiteral("11"));
    QCOMPARE(nextAfter.value(QStringLiteral("sequence")).toString(),
             QStringLiteral("1"));
    const auto samples = payload.value(QStringLiteral("samples")).toArray();
    QCOMPARE(samples.size(), 1);
    QCOMPARE(samples.first().toObject().value(QStringLiteral("sessionEpoch"))
                 .toString(), QStringLiteral("9007199254740993"));
    const auto point = samples.first().toObject().value(QStringLiteral("point")).toObject();
    QCOMPARE(point.value(QStringLiteral("value")).toObject().value(
                 QStringLiteral("value")).toString(), QStringLiteral("9007199254740993"));
    QCOMPARE(point.value(QStringLiteral("quality")).toObject().value(
                 QStringLiteral("validity")).toString(), QStringLiteral("suspect"));
    QCOMPARE(point.value(QStringLiteral("sourceTime")).toObject().value(
                 QStringLiteral("trust")).toString(), QStringLiteral("untrusted"));
    auto nextPage = requestValue;
    nextPage.query += QStringLiteral("&afterSeconds=11&afterNanos=0&"
        "afterNodeId=node-1&afterInstanceId=instance-1&afterStreamId=stream-1&"
        "afterSessionEpoch=9007199254740993&afterSequence=1");
    const auto secondPage = await(api.query(nextPage));
    QCOMPARE(secondPage.status, 200);
    const auto secondPayload = QJsonDocument::fromJson(secondPage.body).object();
    QCOMPARE(secondPayload.value(QStringLiteral("truncated")), QJsonValue(false));
    QVERIFY(secondPayload.value(QStringLiteral("nextAfter")).isNull());
    const auto secondSamples = secondPayload.value(QStringLiteral("samples")).toArray();
    QCOMPARE(secondSamples.size(), 1);
    QCOMPARE(secondSamples.first().toObject().value(QStringLiteral("sequence")).toString(),
             QStringLiteral("2"));
    auto invalidCursor = nextPage;
    invalidCursor.query.replace(QStringLiteral("afterSeconds=11"),
                                QStringLiteral("afterSeconds=12"));
    QCOMPARE(await(api.query(invalidCursor)).status, 400);
    invalidCursor = requestValue;
    invalidCursor.query += QStringLiteral("&afterSeconds=11");
    QCOMPARE(await(api.query(invalidCursor)).status, 400);
    invalidCursor = requestValue;
    invalidCursor.query.replace(QStringLiteral("pointId=point-1"),
                                QStringLiteral("pointId=point%3A1"));
    QCOMPARE(await(api.query(invalidCursor)).status, 403);
    QCOMPARE(reads.load(), 2);
    wrongProject = true;
    const auto invalidRows = await(api.query(requestValue));
    QCOMPARE(invalidRows.status, 503);
    QVERIFY(!invalidRows.body.contains("project-2"));
    wrongProject = false;
    backendState->authorization.bindings.clear();
    QCOMPARE(await(api.query(requestValue)).status, 403);
    QCOMPARE(await(api.query(nextPage)).status, 403);
    QCOMPARE(reads.load(), 3);
    requestValue.query += QStringLiteral("&limit=2");
    QCOMPARE(await(api.query(requestValue)).status, 400);
    QCOMPARE(reads.load(), 3);
    api.stop();
    QVERIFY(worker.stop());
}

QJsonObject eventHistoryRecord()
{
    return {
        {QStringLiteral("eventId"), QStringLiteral("event-1")},
        {QStringLiteral("eventKind"), QStringLiteral("pointTransition")},
        {QStringLiteral("pointId"), QStringLiteral("point-1")},
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("channelId"), QStringLiteral("channel-1")},
        {QStringLiteral("sourceGeneration"), QStringLiteral("3")},
        {QStringLiteral("sequence"), QStringLiteral("18")},
        {QStringLiteral("sourceEventId"), QStringLiteral("设备事件 5")},
        {QStringLiteral("sourceSequence"), QStringLiteral("77")},
        {QStringLiteral("effectiveConfigRevision"), QStringLiteral("revision-old")},
        {QStringLiteral("origin"), QStringLiteral("replay")},
        {QStringLiteral("value"), QJsonObject{
            {QStringLiteral("kind"), QStringLiteral("doublePoint")},
            {QStringLiteral("value"), QStringLiteral("intermediate")}}},
        {QStringLiteral("quality"), QJsonObject{
            {QStringLiteral("validity"), QStringLiteral("suspect")},
            {QStringLiteral("freshness"), QStringLiteral("stale")},
            {QStringLiteral("test"), false},
            {QStringLiteral("substituted"), false},
            {QStringLiteral("raw"), QJsonObject{
                {QStringLiteral("protocol"), QStringLiteral("iec104")},
                {QStringLiteral("bits"), QStringLiteral("128")}}}}},
        {QStringLiteral("sourceTime"), QJsonObject{
            {QStringLiteral("seconds"), QStringLiteral("1700000000")},
            {QStringLiteral("nanos"), 123000000},
            {QStringLiteral("precision"), QStringLiteral("millisecond")},
            {QStringLiteral("trust"), QStringLiteral("untrusted")}}},
        {QStringLiteral("receivedTime"), QJsonObject{
            {QStringLiteral("seconds"), QStringLiteral("1700000000")},
            {QStringLiteral("nanos"), 140000000}}},
    };
}

void TestAuthenticationHttpApi::eventHistoryRequiresCurrentScopeAndPreservesEventCursor()
{
    const auto await = [](QFuture<transport::HttpResponse> future) {
        QFutureWatcher<transport::HttpResponse> watcher;
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        watcher.setFuture(future);
        timeout.start(5000);
        if (!watcher.isFinished()) loop.exec();
        return watcher.isFinished() ? watcher.result() : transport::HttpResponse{503};
    };
    const auto backendState = state();
    identity::BoundedAuthenticationWorker worker(
        [backendState](QString *) -> std::unique_ptr<identity::IIdentityBackend> {
            return std::make_unique<FakeIdentityBackend>(backendState);
        });
    QVERIFY(worker.start());
    const auto issued = identity::SessionTokenService{}.issue(
        backendState->user, QDateTime::currentDateTimeUtc());
    QVERIFY(issued); backendState->issued = *issued; backendState->loggedIn = true;
    std::atomic_int reads{0}; std::atomic_bool wrongProject{false};
    app::HistoryQueryHttpApi api(worker, {});
    api.setEventReader([&](const app::HistoryQuery &query)
        -> persistence::DbResult<QVector<history::EventHistorySample>> {
        ++reads;
        QVector<history::EventHistorySample> rows;
        for (quint64 sequence : {18ULL, 19ULL}) {
            if (query.eventAfter && sequence <= query.eventAfter->sequence) continue;
            auto event = eventHistoryRecord();
            event.insert("sequence", QString::number(sequence));
            event.insert("eventId", QStringLiteral("event-%1").arg(sequence));
            rows.push_back({{wrongProject ? QStringLiteral("other") : query.projectId,
                "node-1", "events-1"}, event});
        }
        return persistence::DbResult<QVector<history::EventHistorySample>>::success(rows);
    });
    auto query = request(QStringLiteral("GET"), QStringLiteral("/api/v1/history/events"));
    query.query = QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=1699999999&"
        "fromNanos=0&throughSeconds=1700000001&throughNanos=0&limit=1");
    query.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName() + '=' + issued->rawToken.toLatin1()));
    QCOMPARE(await(api.queryEvents(query)).status, 403); QCOMPARE(reads.load(),0);
    identity::RoleBinding binding;
    binding.subjectId=backendState->user.userId; binding.roleId="history-reader";
    binding.projectId="project-1"; binding.scopeType=identity::ScopeType::Point;
    binding.scopeId="point-1"; binding.permissions.insert("history.read");
    backendState->authorization.bindings.append(binding);
    const auto response=await(api.queryEvents(query)); QCOMPARE(response.status,200);
    const auto payload=QJsonDocument::fromJson(response.body).object();
    QCOMPARE(payload.value("truncated"),QJsonValue(true));
    const auto sample=payload.value("samples").toArray().first().toObject();
    const auto event=sample.value("event").toObject();
    QCOMPARE(event.value("effectiveConfigRevision"),QJsonValue("revision-old"));
    QCOMPARE(event.value("sourceTime").toObject().value("nanos"),QJsonValue(123000000));
    QVERIFY(!sample.contains("instanceId")); QVERIFY(!sample.contains("sessionEpoch"));
    const auto cursor=payload.value("nextAfter").toObject();
    QCOMPARE(cursor.value("sequence"),QJsonValue("18"));
    QVERIFY(!cursor.contains("instanceId"));
    auto next=query; next.query += QStringLiteral("&afterSeconds=1700000000&afterNanos=140000000&"
        "afterNodeId=node-1&afterStreamId=events-1&afterSequence=18");
    const auto page=await(api.queryEvents(next)); QCOMPARE(page.status,200);
    QCOMPARE(QJsonDocument::fromJson(page.body).object().value("samples").toArray().size(),1);
    auto invalid=next; invalid.query += QStringLiteral("&afterInstanceId=fake");
    QCOMPARE(await(api.queryEvents(invalid)).status,400);
    wrongProject=true; QCOMPARE(await(api.queryEvents(query)).status,503);
    QCOMPARE(reads.load(),3);
    backendState->authorization.bindings.clear();
    QCOMPARE(await(api.queryEvents(next)).status,403); QCOMPARE(reads.load(),3);
    api.stop(); QVERIFY(worker.stop());
}

QTEST_GUILESS_MAIN(TestAuthenticationHttpApi)

#include "test_authentication_http_api.moc"
