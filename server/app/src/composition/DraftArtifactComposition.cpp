#include "powercommscada/app/DraftArtifactComposition.h"

#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/project/PublicationBatch.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>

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
                                std::unique_ptr<PointRepository> points,
                                std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget)
        : m_projects(std::move(projects)), m_revisions(std::move(revisions)),
          m_artifacts(std::move(artifacts)), m_channels(std::move(channels)),
          m_points(std::move(points)), m_budget(std::move(budget)) {}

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
        const auto bundle = m_revisions->runtimeBundleVersions(projectId, revisionId, nodeId, bool(m_budget));
        if (!bundle) return Result::failure(bundle.error());
        if (bundle.value().artifactFormat == "bundle_v1") {
            if (artifact.value()) {
                // A draft with an existing legacy artifact retains that
                // format; a stored bundle alongside it is still invalid.
                if (bundle.value().artifactRowVersion) return Result::failure(unavailable("BUNDLE_MIXED_FORMATS"));
                if (bundle.value().iec104ControlInventoryRequired)
                    return Result::failure({persistence::DbErrorCode::Conflict,QStringLiteral("该草稿已生成旧式工件。请基于当前生效版本建立新草稿后使用分区发布。"),
                        QStringLiteral("BUNDLE_IEC104_CONTROL_INVENTORY_LEGACY_CONFLICT"),false});
                return Result::success({projectId.toString(),revisionId.toString(),nodeId.toString(),revision.value()->rowVersion,
                    artifact.value()->rowVersion,artifact.value()->currentFor(revision.value()->rowVersion),"legacy",bool(m_budget)});
            }
            auto result=bundle.value(); result.bundlePreparationEnabled=bool(m_budget);
            return Result::success(std::move(result));
        }
        return Result::success({projectId.toString(), revisionId.toString(),
            nodeId.toString(), revision.value()->rowVersion,
            artifact.value() ? artifact.value()->rowVersion : 0,
            artifact.value()
                && artifact.value()->currentFor(revision.value()->rowVersion), "legacy", bool(m_budget)});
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

    persistence::DbResult<project::DraftRevisionPage> listDrafts(
        const project::DraftRevisionListRequest &request) override
    {
        return m_revisions->listCurrentDrafts(request.projectId,
            request.beforeRevisionNumber, request.limit);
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

    persistence::DbResult<project::Channel> updateChannel(
        const project::DraftChannelCreateRequest &request) override
    {
        using Result = persistence::DbResult<project::Channel>;
        const auto existing = findChannel(request.channel.projectId,
            request.channel.revisionId, request.channel.channelId);
        if (!existing) return Result::failure(existing.error());
        if (!existing.value()) return Result::failure({persistence::DbErrorCode::NotFound,
            QStringLiteral("草稿通道不存在"), QStringLiteral("CHANNEL_NOT_FOUND"), false});
        if (existing.value()->nodeId != request.channel.nodeId
            || existing.value()->role != request.channel.role
            || existing.value()->protocolId != request.channel.protocolId)
            return Result::failure({persistence::DbErrorCode::InvalidData,
                QStringLiteral("此入口不能改变通道身份、节点或协议"),
                QStringLiteral("CHANNEL_IDENTITY_CHANGE_REJECTED"), false});
        return m_channels->updateInDraft(request.channel,
            request.expectedRevisionRowVersion, request.expectedChannelRowVersion);
    }

    persistence::DbResult<quint64> deleteChannel(
        const project::DraftChannelDeleteRequest &request) override
    {
        using Result = persistence::DbResult<quint64>;
        const auto revision = findDraft(request.projectId, request.revisionId);
        if (!revision) return Result::failure(revision.error());
        if (!revision.value()) return Result::failure({persistence::DbErrorCode::NotFound,
            QStringLiteral("草稿修订不存在"), QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        return m_channels->deleteInDraft(request.projectId, request.revisionId,
            request.channelId, request.expectedRevisionRowVersion, request.expectedChannelRowVersion);
    }

    persistence::DbResult<project::DraftChannelPage> listChannels(
        const project::DraftChannelListRequest &request) override
    {
        using Result = persistence::DbResult<project::DraftChannelPage>;
        if (request.limit < 1 || request.limit > 100)
            return Result::failure({persistence::DbErrorCode::InvalidData,
                QStringLiteral("通道分页参数无效"), QStringLiteral("CHANNEL_LIST_INVALID"), false});
        const auto revision = findDraft(request.projectId, request.revisionId);
        if (!revision) return Result::failure(revision.error());
        if (!revision.value()) return Result::failure({persistence::DbErrorCode::NotFound,
            QStringLiteral("草稿修订不存在"), QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        const auto channels = m_channels->list(request.revisionId,
            request.afterChannelId, request.limit + 1);
        if (!channels) return Result::failure(channels.error());
        const auto after = findDraft(request.projectId, request.revisionId);
        if (!after) return Result::failure(after.error());
        if (!after.value() || after.value()->rowVersion != revision.value()->rowVersion)
            return Result::failure({persistence::DbErrorCode::Conflict,
                QStringLiteral("草稿在读取期间变化，请重新加载"),
                QStringLiteral("DRAFT_LIST_REVISION_CHANGED"), false});
        project::DraftChannelPage page;
        page.revisionRowVersion = revision.value()->rowVersion;
        page.channels = channels.value();
        if (page.channels.size() > request.limit) {
            page.channels.removeLast();
            page.nextAfterChannelId = page.channels.last().channelId;
        }
        return Result::success(std::move(page));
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
        if(!request.referencePointId.isEmpty())return m_points->createReferencedInDraft(request.point,request.expectedRevisionRowVersion,request.referencePointId,request.expectedReferenceRowVersion,request.shiftGeneratedAddresses);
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

    persistence::DbResult<project::LogicalPoint> updatePoint(
        const project::DraftPointCreateRequest &request) override
    {
        using Result = persistence::DbResult<project::LogicalPoint>;
        const auto existing = findPoint(request.point.projectId,
            request.point.revisionId, request.point.pointId);
        if (!existing) return Result::failure(existing.error());
        if (!existing.value()) return Result::failure({persistence::DbErrorCode::NotFound,
            QStringLiteral("草稿逻辑点不存在"), QStringLiteral("POINT_NOT_FOUND"), false});
        if (existing.value()->type != request.point.type)
            return Result::failure({persistence::DbErrorCode::InvalidData,
                QStringLiteral("此入口不能改变逻辑点稳定身份或类型"),
                QStringLiteral("POINT_IDENTITY_CHANGE_REJECTED"), false});
        auto point = request.point;
        if (!request.stateSemanticsProvided)
            point.stateSemantics = existing.value()->stateSemantics;
        return m_points->updateInDraft(point,
            request.expectedRevisionRowVersion, request.expectedPointRowVersion);
    }

    persistence::DbResult<quint64> pastePoints(
        const project::DraftPointPasteRequest &request, const std::function<bool()> &authorize) override
    {
        return m_points->pasteInDraft(request.points, request.expectedRevisionRowVersion,
            request.referencePointId, request.expectedReferenceRowVersion, authorize);
    }

    persistence::DbResult<quint64> deletePoint(
        const project::DraftPointDeleteRequest &request, const std::function<bool()> &authorize) override
    {
        return m_points->deleteInDraft(request.projectId, request.revisionId,
            request.pointId, request.expectedRevisionRowVersion, request.expectedPointRowVersion, authorize);
    }

    persistence::DbResult<project::DraftPointPage> listPoints(
        const project::DraftPointListRequest &request) override
    {
        using Result = persistence::DbResult<project::DraftPointPage>;
        if (request.limit < 1 || request.limit > 100)
            return Result::failure({persistence::DbErrorCode::InvalidData,
                QStringLiteral("逻辑点分页参数无效"), QStringLiteral("POINT_LIST_INVALID"), false});
        const auto revision = findDraft(request.projectId, request.revisionId);
        if (!revision) return Result::failure(revision.error());
        if (!revision.value()) return Result::failure({persistence::DbErrorCode::NotFound,
            QStringLiteral("草稿修订不存在"), QStringLiteral("DRAFT_REVISION_NOT_FOUND"), false});
        if (request.expectedRevisionRowVersion
            && revision.value()->rowVersion != request.expectedRevisionRowVersion)
            return Result::failure({persistence::DbErrorCode::Conflict,
                QStringLiteral("草稿版本已变化，请重新加载"), QStringLiteral("DRAFT_LIST_REVISION_CHANGED"), false});
        project::DraftPointPage page;
        page.revisionRowVersion = revision.value()->rowVersion;
        if (request.pageNumber > 0) {
            if (!request.afterPointId.isEmpty())
                return Result::failure({persistence::DbErrorCode::InvalidData,
                    QStringLiteral("不能混用页码与游标"), QStringLiteral("POINT_PAGE_INVALID"), false});
            const auto numbered = m_points->pageInChannel(request.revisionId, request.channelId,
                request.searchText, request.pageNumber, request.limit, request.lastPage,request.pointKind);
            if (!numbered) return Result::failure(numbered.error());
            page.points = numbered.value().points;
            page.pageNumber = numbered.value().pageNumber;
            page.pageSize = request.limit;
            page.totalPages = numbered.value().totalPages;
            page.totalCount = numbered.value().totalCount;
            page.afterPointId = numbered.value().afterPointId;
            if (page.pageNumber < page.totalPages && !page.points.isEmpty())
                page.nextAfterPointId = page.points.last().pointId;
        } else {
            const auto points = m_points->searchInChannel(request.revisionId,
                request.afterPointId, request.channelId, request.searchText, request.limit + 1);
            if (!points) return Result::failure(points.error());
            page.points = points.value();
            if (page.points.size() > request.limit) {
                page.points.removeLast();
                page.nextAfterPointId = page.points.last().pointId;
            }
        }
        const auto after = findDraft(request.projectId, request.revisionId);
        if (!after) return Result::failure(after.error());
        if (!after.value() || after.value()->rowVersion != revision.value()->rowVersion)
            return Result::failure({persistence::DbErrorCode::Conflict,
                QStringLiteral("草稿在读取期间变化，请重新加载"),
                QStringLiteral("DRAFT_LIST_REVISION_CHANGED"), false});
        return Result::success(std::move(page));
    }

    persistence::DbResult<project::DraftArtifactVersions> prepareBundle(
        const project::DraftArtifactSaveRequest &request,
        const identity::CurrentSessionResult &session) override
    {
        using R = persistence::DbResult<project::DraftArtifactVersions>;
        if (!m_budget || !request.runtimeModelJson.isEmpty() || request.artifactFormat != "bundle_v1")
            return R::failure({persistence::DbErrorCode::InvalidData,"分区工件准备未启用","BUNDLE_PREPARATION_DISABLED",false});
        if (!project::publicationBatchAuthorized(session,request.projectId,false))
            return R::failure({persistence::DbErrorCode::PermissionDenied,"无权准备发布工件","BUNDLE_PREPARATION_DENIED",false});
        auto lease=m_budget->tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
        if (!lease) return R::failure({persistence::DbErrorCode::CapacityExceeded,"分块工件准备忙碌","BUNDLE_PREPARATION_BUSY",true});
        const auto revision=m_revisions->findById(request.revisionId);
        if (!revision) return R::failure(revision.error());
        if (!revision.value() || revision.value()->projectId!=request.projectId)
            return R::failure({persistence::DbErrorCode::NotFound,"草稿不存在","BUNDLE_DRAFT_NOT_FOUND",false});
        equipment::ScopeAuthorization actor;
        actor.actorUserId=session.success->user.userId; actor.sessionId=session.success->session.sessionId;
        actor.authzVersion=session.success->user.authzVersion; actor.publicationAllowed=true;
        const auto saved=m_revisions->prepareRuntimeBundle(request.revisionId,request.expectedRevisionRowVersion,
            request.nodeId,request.expectedArtifactRowVersion,&actor,
            PowerComm::ForwardWire::RuntimePartitionLimits::ExtendedPointsPerPartition);
        if (!saved) return R::failure(saved.error());
        return R::success({request.projectId,request.revisionId,request.nodeId,request.expectedRevisionRowVersion,
            saved.value().rowVersion,true,"bundle_v1",true});
    }

    persistence::DbResult<project::NodeRuntimeArtifact> save(
        const project::DraftArtifactSaveRequest &request) override
    {
        using Result = persistence::DbResult<project::NodeRuntimeArtifact>;
        const auto current=m_revisions->runtimeBundleVersions(request.projectId,request.revisionId,request.nodeId,false);
        if(!current)return Result::failure(current.error());
        if(current.value().iec104ControlInventoryRequired)
            return Result::failure({persistence::DbErrorCode::Conflict,QStringLiteral("遥控遥调映射需要分区发布，不能生成旧式工件"),
                QStringLiteral("BUNDLE_IEC104_CONTROL_INVENTORY_REQUIRED"),false});
        if (!request.runtimeModelJson.isEmpty()) {
            const auto loaded=m_revisions->loadDraftRuntimeModelSource(request.revisionId);
            if (!loaded) return Result::failure(loaded.error());
            const auto &source=loaded.value();
            if (source.revision.projectId!=request.projectId || source.revision.status!=project::ProjectRevisionStatus::Draft
                || source.revision.rowVersion!=request.expectedRevisionRowVersion)
                return Result::failure({persistence::DbErrorCode::Conflict,"草稿已变化","NODE_MODEL_REVISION_CONFLICT",false});
            integration::forward_::FrameworkAppRuntimeModelValidator validator;
            QByteArray canonical;
            if (!validator.canonicalize(request.runtimeModelJson,&canonical))
                return Result::failure({persistence::DbErrorCode::InvalidData,"高级模型或SCL预检失败","NODE_MODEL_PREFLIGHT_INVALID",false});
            const auto model=QJsonDocument::fromJson(canonical).object();
            QHash<QString,project::Channel> channels;
            QHash<QString,project::LogicalPoint> points;
            for (const auto &channel:source.channels) channels.insert(channel.channelId,channel);
            for (const auto &point:source.points) points.insert(point.pointId,point);
            for (const auto &entry:model.value("channels").toArray()) {
                const auto channel=entry.toObject();
                const auto draft=channels.constFind(channel.value("id").toString());
                if (draft==channels.cend() || draft->nodeId!=request.nodeId || draft->protocolId!="iec61850"
                    || draft->role!=project::ChannelRole::Acquisition || channel.value("protocol").toInt()!=1
                    || channel.value("role").toInt()!=0 || channel.value("enabled").toBool()!=draft->enabled)
                    return Result::failure({persistence::DbErrorCode::InvalidData,"模型通道不属于此节点草稿","NODE_MODEL_CHANNEL_SCOPE_INVALID",false});
            }
            for (const auto &entry:model.value("points").toArray()) {
                const auto point=entry.toObject();
                const auto draft=points.constFind(point.value("id").toString());
                const int type=point.value("valueType").toInt(-1),kind=point.value("kind").toInt(-1);
                if (draft==points.cend() || (draft->type==project::LogicalPointType::SinglePoint ? (type!=0 || kind!=0)
                    : draft->type==project::LogicalPointType::Analog ? ((type!=1 && type!=2) || kind!=1) : true))
                    return Result::failure({persistence::DbErrorCode::InvalidData,"模型点位未定义或种类不符合草稿","NODE_MODEL_POINT_SCOPE_INVALID",false});
                for (const auto &input:draft->iec104Inputs) if (input.enabled)
                    return Result::failure({persistence::DbErrorCode::InvalidData,"逻辑点已有104来源","NODE_MODEL_DUPLICATE_SOURCE",false});
            }
            QHash<QString,integration::forward_::PublishedInputBinding> bindings;
            if (!validator.inputBindings(canonical,&bindings) || bindings.size()!=model.value("points").toArray().size())
                return Result::failure({persistence::DbErrorCode::InvalidData,"高级模型必须每点一个MMS采集来源","NODE_MODEL_SOURCE_SET_INVALID",false});
            project::NodeDraftRuntimeModel node;
            node.projectId=request.projectId;node.revisionId=request.revisionId;node.nodeId=request.nodeId;
            node.sourceRowVersion=request.expectedRevisionRowVersion;node.modelJson=canonical;
            node.modelSha256=QCryptographicHash::hash(canonical,QCryptographicHash::Sha256).toHex();
            return m_artifacts->saveFromDraft(node,request.expectedArtifactRowVersion);
        }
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
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> m_budget;
};

} // namespace

std::unique_ptr<project::BoundedDraftArtifactWorker> createMySqlDraftArtifactWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget)
{
    constexpr unsigned long idleTimeoutMilliseconds = 60000;
    return std::make_unique<project::BoundedDraftArtifactWorker>(
        [settings, secrets = std::move(secrets), budget = std::move(budget)](QString *error)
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
                channels.takeValue(), points.takeValue(), budget);
        }, idleTimeoutMilliseconds);
}

} // namespace powercommscada::app
