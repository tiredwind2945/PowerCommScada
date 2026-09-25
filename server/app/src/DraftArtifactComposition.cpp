#include "powercommscada/app/DraftArtifactComposition.h"

#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/project/DraftRuntimeModelService.h"

#include <utility>

namespace powercommscada::app {
namespace {
using namespace powercommscada;
using RevisionRepository = persistence::mysql::MySqlProjectRevisionRepository;
using ArtifactRepository = persistence::mysql::MySqlNodeRuntimeArtifactRepository;
using ProjectRepository = persistence::mysql::MySqlProjectRepository;
using ChannelRepository = persistence::mysql::MySqlChannelRepository;
using PointRepository = persistence::mysql::MySqlLogicalPointRepository;

persistence::DbError unavailable(QString code)
{
    return {persistence::DbErrorCode::Unavailable,
        QStringLiteral("草稿工件仓储不可用"), std::move(code), true};
}

class ScopedPasswordWipe final
{
public:
    explicit ScopedPasswordWipe(QString &value) : m_value(value) {}
    ~ScopedPasswordWipe()
    {
        m_value.detach();
        for (QChar &character : m_value) character = QChar{};
        m_value.clear();
    }
private:
    QString &m_value;
};

class MySqlDraftArtifactOperations final : public project::IDraftArtifactOperations
{
public:
    MySqlDraftArtifactOperations(std::unique_ptr<ProjectRepository> projects,
                                std::unique_ptr<RevisionRepository> revisions,
                                std::unique_ptr<ArtifactRepository> artifacts,
                                std::unique_ptr<ChannelRepository> channels,
                                std::unique_ptr<PointRepository> points)
        : m_projects(std::move(projects)), m_revisions(std::move(revisions)),
          m_artifacts(std::move(artifacts)), m_channels(std::move(channels)),
          m_points(std::move(points)) {}

    persistence::DbResult<project::ProjectRevision> createDraft(
        const project::DraftCreateRequest &request) override
    {
        using Result = persistence::DbResult<project::ProjectRevision>;
        const auto storedProject = m_projects->findById(request.projectId);
        if (!storedProject) return Result::failure(storedProject.error());
        if (!storedProject.value())
            return Result::failure({persistence::DbErrorCode::NotFound,
                QStringLiteral("工程不存在"), QStringLiteral("PROJECT_NOT_FOUND"), false});
        if (storedProject.value()->status == project::ProjectStatus::Disabled
            || storedProject.value()->rowVersion != request.expectedProjectRowVersion
            || storedProject.value()->activeRevisionId != request.expectedActiveRevisionId)
            return Result::failure({persistence::DbErrorCode::Conflict,
                QStringLiteral("工程状态或基线已变化"),
                QStringLiteral("DRAFT_PROJECT_BASELINE_CONFLICT"), false});
        quint64 baseRowVersion = 0;
        if (!request.expectedActiveRevisionId.isEmpty()) {
            const auto base = m_revisions->findById(request.expectedActiveRevisionId);
            if (!base) return Result::failure(base.error());
            if (!base.value() || base.value()->projectId != request.projectId
                || base.value()->status != project::ProjectRevisionStatus::Published)
                return Result::failure({persistence::DbErrorCode::Conflict,
                    QStringLiteral("工程生效基线不可用"),
                    QStringLiteral("DRAFT_BASE_REVISION_CONFLICT"), false});
            baseRowVersion = base.value()->rowVersion;
        }
        project::ProjectRevision draft;
        draft.projectId = request.projectId;
        draft.revisionId = request.revisionId;
        draft.basedOnRevisionId = request.expectedActiveRevisionId;
        draft.changeNote = request.changeNote;
        return m_revisions->createDraft(draft, request.expectedProjectRowVersion,
                                        baseRowVersion);
    }

    persistence::DbResult<project::DraftArtifactVersions> versions(
        QStringView projectId, QStringView revisionId, QStringView nodeId) override
    {
        using Result = persistence::DbResult<project::DraftArtifactVersions>;
        const auto revision = m_revisions->findById(revisionId);
        if (!revision) return Result::failure(revision.error());
        if (!revision.value() || revision.value()->projectId != projectId)
            return Result::failure({persistence::DbErrorCode::NotFound,
                QStringLiteral("草稿修订不存在"),
                QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        if (revision.value()->status != project::ProjectRevisionStatus::Draft)
            return Result::failure({persistence::DbErrorCode::Conflict,
                QStringLiteral("修订已发布，不能生成草稿工件"),
                QStringLiteral("DRAFT_REVISION_PUBLISHED"), false});
        const auto artifact = m_artifacts->find(revisionId, nodeId);
        if (!artifact) return Result::failure(artifact.error());
        if (artifact.value() && artifact.value()->projectId != projectId)
            return Result::failure(unavailable(
                QStringLiteral("DRAFT_ARTIFACT_PROJECT_MISMATCH")));
        return Result::success({projectId.toString(), revisionId.toString(),
            nodeId.toString(), revision.value()->rowVersion,
            artifact.value() ? artifact.value()->rowVersion : 0,
            artifact.value()
                && artifact.value()->currentFor(revision.value()->rowVersion)});
    }

    persistence::DbResult<std::optional<project::ProjectRevision>> findDraft(
        QStringView projectId, QStringView revisionId) override
    {
        using Result = persistence::DbResult<std::optional<project::ProjectRevision>>;
        const auto stored = m_revisions->findById(revisionId);
        if (!stored) return Result::failure(stored.error());
        if (!stored.value() || stored.value()->projectId != projectId
            || stored.value()->status != project::ProjectRevisionStatus::Draft)
            return Result::success(std::nullopt);
        return stored;
    }

    persistence::DbResult<project::Channel> createChannel(
        const project::DraftChannelCreateRequest &request) override
    {
        const auto revision = m_revisions->findById(request.channel.revisionId);
        if (!revision)
            return persistence::DbResult<project::Channel>::failure(revision.error());
        if (!revision.value()
            || revision.value()->projectId != request.channel.projectId)
            return persistence::DbResult<project::Channel>::failure({
                persistence::DbErrorCode::NotFound, QStringLiteral("草稿修订不存在"),
                QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        return m_channels->createInDraft(request.channel,
                                         request.expectedRevisionRowVersion);
    }

    persistence::DbResult<std::optional<project::Channel>> findChannel(
        QStringView projectId, QStringView revisionId,
        QStringView channelId) override
    {
        using Result = persistence::DbResult<std::optional<project::Channel>>;
        const auto revision = m_revisions->findById(revisionId);
        if (!revision) return Result::failure(revision.error());
        if (!revision.value() || revision.value()->projectId != projectId
            || revision.value()->status != project::ProjectRevisionStatus::Draft)
            return Result::success(std::nullopt);
        const auto stored = m_channels->find(revisionId, channelId);
        if (!stored) return Result::failure(stored.error());
        if (!stored.value() || stored.value()->projectId != projectId)
            return Result::success(std::nullopt);
        return stored;
    }

    persistence::DbResult<project::LogicalPoint> createPoint(
        const project::DraftPointCreateRequest &request) override
    {
        const auto revision = m_revisions->findById(request.point.revisionId);
        if (!revision)
            return persistence::DbResult<project::LogicalPoint>::failure(
                revision.error());
        if (!revision.value()
            || revision.value()->projectId != request.point.projectId)
            return persistence::DbResult<project::LogicalPoint>::failure({
                persistence::DbErrorCode::NotFound, QStringLiteral("草稿修订不存在"),
                QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        return m_points->createInDraft(request.point,
                                       request.expectedRevisionRowVersion);
    }

    persistence::DbResult<std::optional<project::LogicalPoint>> findPoint(
        QStringView projectId, QStringView revisionId,
        QStringView pointId) override
    {
        using Result = persistence::DbResult<std::optional<project::LogicalPoint>>;
        const auto revision = m_revisions->findById(revisionId);
        if (!revision) return Result::failure(revision.error());
        if (!revision.value() || revision.value()->projectId != projectId
            || revision.value()->status != project::ProjectRevisionStatus::Draft)
            return Result::success(std::nullopt);
        const auto stored = m_points->find(revisionId, pointId);
        if (!stored) return Result::failure(stored.error());
        if (!stored.value() || stored.value()->projectId != projectId)
            return Result::success(std::nullopt);
        return stored;
    }

    persistence::DbResult<project::NodeRuntimeArtifact> save(
        const project::DraftArtifactSaveRequest &request) override
    {
        using Result = persistence::DbResult<project::NodeRuntimeArtifact>;
        project::DraftRuntimeModelService service(*m_revisions, m_builder);
        const auto model = service.buildForNode(request.revisionId,
            request.expectedRevisionRowVersion, request.nodeId);
        if (!model) return Result::failure(model.error());
        if (model.value().projectId != request.projectId)
            return Result::failure({persistence::DbErrorCode::NotFound,
                QStringLiteral("草稿修订不存在"),
                QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        return m_artifacts->saveFromDraft(model.value(),
            request.expectedArtifactRowVersion);
    }

private:
    std::unique_ptr<ProjectRepository> m_projects;
    std::unique_ptr<RevisionRepository> m_revisions;
    std::unique_ptr<ArtifactRepository> m_artifacts;
    std::unique_ptr<ChannelRepository> m_channels;
    std::unique_ptr<PointRepository> m_points;
    integration::forward_::FrameworkAppRuntimeModelBuilder m_builder;
};

} // namespace

std::unique_ptr<project::BoundedDraftArtifactWorker> createMySqlDraftArtifactWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets)
{
    return std::make_unique<project::BoundedDraftArtifactWorker>(
        [settings, secrets = std::move(secrets)](QString *error)
            -> std::unique_ptr<project::IDraftArtifactOperations> {
            if (!settings.enabled || !secrets) {
                if (error) *error = QStringLiteral("草稿工件需要身份数据库配置");
                return nullptr;
            }
            QString password;
            ScopedPasswordWipe passwordWipe(password);
            if (!settings.mysql.allowEmptyPassword) {
                const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
                if (!secret.succeeded()) {
                    if (error) *error = QStringLiteral("无法解析草稿工件数据库口令引用");
                    return nullptr;
                }
                password = QString::fromUtf8(secret.value->bytes());
            }
            persistence::mysql::MySqlProbeConfig connection;
            connection.host = settings.mysql.host;
            connection.port = settings.mysql.port;
            connection.databaseName = settings.mysql.databaseName;
            connection.username = settings.mysql.username;
            connection.connectOptions = settings.mysql.connectOptions;
            auto projects = ProjectRepository::connect(connection, password);
            if (!projects) {
                if (error) *error = QStringLiteral("MySQL 草稿工件仓储初始化失败");
                return nullptr;
            }
            auto revisions = RevisionRepository::connect(connection, password);
            if (!revisions) {
                if (error) *error = QStringLiteral("MySQL 草稿工件仓储初始化失败");
                return nullptr;
            }
            auto artifacts = ArtifactRepository::connect(connection, password);
            if (!artifacts) {
                if (error) *error = QStringLiteral("MySQL 草稿工件仓储初始化失败");
                return nullptr;
            }
            auto channels = ChannelRepository::connect(connection, password);
            if (!channels) {
                if (error) *error = QStringLiteral("MySQL 草稿通道仓储初始化失败");
                return nullptr;
            }
            auto points = PointRepository::connect(connection, password);
            if (!points) {
                if (error) *error = QStringLiteral("MySQL 草稿点位仓储初始化失败");
                return nullptr;
            }
            return std::make_unique<MySqlDraftArtifactOperations>(
                projects.takeValue(), revisions.takeValue(), artifacts.takeValue(),
                channels.takeValue(), points.takeValue());
        });
}

} // namespace powercommscada::app
