#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"

#include <QDeadlineTimer>
#include <QMap>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <algorithm>
#include <tuple>

namespace powercommscada::persistence::mysql {
namespace {
DbError failure(DbErrorCode code, QString diagnostic)
{ return {code, QStringLiteral("运行目录暂不可用"), std::move(diagnostic), code == DbErrorCode::Timeout}; }
DbError sqlFailure(const QSqlError &error)
{
    return failure(error.type() == QSqlError::ConnectionError ? DbErrorCode::Unavailable : DbErrorCode::Internal,
                   QStringLiteral("MYSQL_RUNTIME_CATALOG_QUERY_FAILED"));
}
project::Project projectRow(const QSqlQuery &row)
{
    project::Project result;
    result.projectId = row.value(0).toString(); result.name = row.value(1).toString();
    project::parseProjectStatus(row.value(2).toString(), &result.status);
    result.activeRevisionId = row.value(3).toString(); result.rowVersion = row.value(4).toULongLong();
    return result;
}
struct PointAccumulator {
    project::RuntimeCatalogPoint point;
    bool current = false;
    quint64 revisionNumber = 0;
};
struct ChannelRow { QString nodeId; QString name; bool enabled = false; };
QString rowKey(QStringView revision, QStringView channel)
{ return revision.toString() + QChar{0x1f} + channel.toString(); }
}
class MySqlRuntimeCatalogRepository::Impl {
public:
    QString name;
    QSqlDatabase db;
    ThreadBoundResource owner;
    explicit Impl(QString connection) : name(std::move(connection)) {}
    ~Impl() { db.close(); db = {}; removeMySqlDatabase(name); }
};
MySqlRuntimeCatalogRepository::MySqlRuntimeCatalogRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlRuntimeCatalogRepository::~MySqlRuntimeCatalogRepository() = default;
DbResult<std::unique_ptr<MySqlRuntimeCatalogRepository>> MySqlRuntimeCatalogRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlRuntimeCatalogRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable())
        return Result::failure(failure(DbErrorCode::Unavailable, QStringLiteral("QMYSQL_DRIVER_MISSING")));
    auto impl = std::make_unique<Impl>(QStringLiteral("runtime-catalog-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    impl->db = registerMySqlDatabase(impl->name);
    impl->db.setHostName(config.host); impl->db.setPort(config.port);
    impl->db.setDatabaseName(config.databaseName); impl->db.setConnectOptions(config.connectOptions);
    if (!impl->db.open(config.username, password.toString())) return Result::failure(sqlFailure(impl->db.lastError()));
    QSqlQuery utc(impl->db);
    if (!utc.exec(QStringLiteral("SET time_zone = '+00:00'"))) return Result::failure(sqlFailure(utc.lastError()));
    return Result::success(std::unique_ptr<MySqlRuntimeCatalogRepository>(new MySqlRuntimeCatalogRepository(std::move(impl))));
}
DbResult<QList<project::Project>> MySqlRuntimeCatalogRepository::projects(QStringView after, int limit)
{
    using Result = DbResult<QList<project::Project>>;
    const auto access = m_impl->owner.verifyAccess(u"runtime-catalog");
    if (!access) return Result::failure(access.error());
    if (limit < 1 || limit > 101) return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CATALOG_LIMIT_INVALID")));
    QSqlQuery query(m_impl->db);
    query.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ project_id,name,project_status,active_revision_id,row_version "
        "FROM projects WHERE project_id>? ORDER BY project_id LIMIT ?"));
    // A default QStringView produces a null QString; QMYSQL would bind SQL NULL,
    // making project_id > NULL match nothing. The first page uses a real empty string.
    query.addBindValue(after.isEmpty() ? QStringLiteral("") : after.toString()); query.addBindValue(limit);
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError()));
    QList<project::Project> result;
    while (query.next()) result.append(projectRow(query));
    return Result::success(std::move(result));
}
DbResult<void> MySqlRuntimeCatalogRepository::verifyBaseline(const project::Project &baseline)
{
    const auto access = m_impl->owner.verifyAccess(u"runtime-catalog");
    if (!access) return access;
    QSqlQuery query(m_impl->db);
    query.prepare(QStringLiteral("SELECT project_status,active_revision_id,row_version FROM projects WHERE project_id=?"));
    query.addBindValue(baseline.projectId);
    if (!query.exec()) return DbResult<void>::failure(sqlFailure(query.lastError()));
    if (!query.next() || query.value(0).toString() != project::projectStatusName(baseline.status)
        || query.value(1).toString() != baseline.activeRevisionId || query.value(2).toULongLong() != baseline.rowVersion)
        return DbResult<void>::failure(failure(DbErrorCode::Conflict, QStringLiteral("RUNTIME_CATALOG_CHANGED")));
    return DbResult<void>::success();
}
DbResult<project::RuntimeCatalogSnapshot> MySqlRuntimeCatalogRepository::snapshot(
    QStringView projectId, project::RuntimeCatalogPurpose purpose)
{
    return readSnapshot(projectId,purpose,false);
}
DbResult<std::optional<project::RuntimeCatalogSnapshot>> MySqlRuntimeCatalogRepository::partitionPage(
    QStringView projectId, QStringView after, QStringView text, QStringView exactPointId)
{
    using R=DbResult<std::optional<project::RuntimeCatalogSnapshot>>;
    const auto access=m_impl->owner.verifyAccess(u"runtime-catalog");
    if (!access) return R::failure(access.error());
    QSqlQuery q(m_impl->db);
    q.prepare("SELECT b.revision_id FROM project_runtime_bundles b JOIN projects p "
              "ON p.active_revision_id=b.revision_id WHERE p.project_id=? LIMIT 1");
    q.addBindValue(projectId.toString());
    if (!q.exec()) return R::failure(sqlFailure(q.lastError()));
    if (!q.next()) return R::success(std::nullopt);
    const auto revision=q.value(0).toString(); q.finish();
    auto page=readSnapshot(projectId,project::RuntimeCatalogPurpose::Realtime,true,after,text,exactPointId);
    if (!page) return R::failure(page.error());
    if (page.value().project.activeRevisionId!=revision)
        return R::failure(failure(DbErrorCode::Conflict,"RUNTIME_CATALOG_CHANGED"));
    return R::success(page.takeValue());
}
DbResult<project::RuntimeCatalogSnapshot> MySqlRuntimeCatalogRepository::readSnapshot(
    QStringView projectId, project::RuntimeCatalogPurpose purpose, bool paged, QStringView after, QStringView text, QStringView exactPointId)
{
    using Result = DbResult<project::RuntimeCatalogSnapshot>;
    const auto access = m_impl->owner.verifyAccess(u"runtime-catalog");
    if (!access) return Result::failure(access.error());
    QSqlQuery isolation(m_impl->db);
    if (!isolation.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        || !isolation.exec(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT")))
        return Result::failure(sqlFailure(isolation.lastError()));
    struct ReadEnd { QSqlDatabase &db; ~ReadEnd() { db.rollback(); } } end{m_impl->db};
    QDeadlineTimer deadline(10000);
    project::RuntimeCatalogSnapshot result;
    QSqlQuery projectQuery(m_impl->db);
    projectQuery.prepare(QStringLiteral("SELECT project_id,name,project_status,active_revision_id,row_version FROM projects WHERE project_id=?"));
    projectQuery.addBindValue(projectId.toString());
    if (!projectQuery.exec()) return Result::failure(sqlFailure(projectQuery.lastError()));
    if (!projectQuery.next()) return Result::failure(failure(DbErrorCode::NotFound, QStringLiteral("RUNTIME_PROJECT_NOT_FOUND")));
    result.project = projectRow(projectQuery);
    const bool history = purpose == project::RuntimeCatalogPurpose::History;
    if (!history && (result.project.status != project::ProjectStatus::Active || result.project.activeRevisionId.isEmpty()))
        return Result::success(std::move(result));
    // Read once per active revision, not once per point: setup_json may contain
    // MiBs of original point tables. History reads still retain old samples.
    bool historyEnabled=false;
    bool historyUnsupported=false;
    if (!result.project.activeRevisionId.isEmpty()) {
        QSqlQuery setting(m_impl->db);
        setting.prepare(QStringLiteral("SELECT JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.historyRecordingEnabled'), JSON_UNQUOTE(JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.scheme')) FROM project_engineering_setups WHERE revision_id=?"));
        setting.addBindValue(result.project.activeRevisionId);
        if (!setting.exec()) return Result::failure(sqlFailure(setting.lastError()));
        if (setting.next()) {
            const auto scheme=setting.value(1).toString();
            if (scheme==u"forward") {
                // This business is realtime only; it never offers history.
                historyEnabled=false;
                historyUnsupported=true;
            } else {
                historyEnabled=scheme==u"auxiliary"||scheme==u"central";
                if (!setting.value(0).isNull()) {
                    const auto value=setting.value(0).toString();
                    if (value!=u"true" && value!=u"false")
                        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("HISTORY_SWITCH_INVALID")));
                    historyEnabled=value==u"true";
                }
            }
        }
        if (historyEnabled) {
            // Same temporary limit as capture: over 10000 points reports no
            // history capability even if the saved switch is still on.
            QSqlQuery size(m_impl->db);
            size.prepare(QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? LIMIT 1 OFFSET ?"));
            size.addBindValue(result.project.activeRevisionId);
            size.addBindValue(history::MaximumHistoryPoints);
            if (!size.exec()) return Result::failure(sqlFailure(size.lastError()));
            if (size.next()) { historyEnabled=false; historyUnsupported=true; }
        }
    }
    const QString selection = history ? QString{} : QStringLiteral(" AND r.revision_id=?");
    const auto bindProject = [&](QSqlQuery &query) {
        query.addBindValue(projectId.toString());
        if (!history) query.addBindValue(result.project.activeRevisionId);
    };
    QMap<QString, ChannelRow> channelRows;
    QMap<QString, project::RuntimeCatalogChannel> channels;
    QMap<QString, PointAccumulator> points;
    qsizetype rowsRead = 0;
    const auto budget = [&]() { return ++rowsRead <= MaximumMetadataRows && !deadline.hasExpired(); };
    const auto budgetError = [&]() { return failure(deadline.hasExpired() ? DbErrorCode::Timeout : DbErrorCode::CapacityExceeded,
                                                    QStringLiteral("RUNTIME_CATALOG_BUDGET_EXCEEDED")); };
    const auto currentRevision = [&](QStringView revision) {
        return result.project.status == project::ProjectStatus::Active && revision == result.project.activeRevisionId;
    };
    const auto addChannel = [&](QString node, QString channelId, QString name, bool current) {
        const auto key = project::runtimeCatalogChannelKey(node, channelId);
        auto found = channels.find(key);
        if (found == channels.end() || current)
            channels.insert(key, {key, std::move(node), channelId, name.isEmpty() ? channelId : std::move(name), !current});
        return key;
    };
    QSqlQuery channelQuery(m_impl->db);
    channelQuery.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ c.revision_id,c.channel_id,c.node_id,c.enabled,c.channel_role,c.protocol_id "
        "FROM project_channels c JOIN project_revisions r ON r.revision_id=c.revision_id "
        "WHERE r.project_id=? AND r.revision_status='published'") + selection + QStringLiteral(" ORDER BY r.revision_number,c.channel_id LIMIT 262145"));
    bindProject(channelQuery);
    if (!channelQuery.exec()) return Result::failure(sqlFailure(channelQuery.lastError()));
    while (channelQuery.next()) {
        if (!budget()) return Result::failure(budgetError());
        const QString role = channelQuery.value(4).toString();
        channelRows.insert(rowKey(channelQuery.value(0).toString(), channelQuery.value(1).toString()),
            {channelQuery.value(2).toString(), channelQuery.value(1).toString(), channelQuery.value(3).toBool()
                && (role == u"acquisition" || role == u"bidirectional") && channelQuery.value(5).toString() == u"iec104"
                && channelQuery.value(2).toString() != u"unassigned"});
    }
    QSqlQuery pointQuery(m_impl->db);
    pointQuery.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ p.revision_id,p.point_id,p.point_name,p.unit,p.point_type,p.iec104_inputs,r.revision_number,p.history_policy,CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END,OCTET_LENGTH(p.state_semantics) "
        "FROM logical_points p JOIN project_revisions r ON r.revision_id=p.revision_id "
        "WHERE r.project_id=? AND r.revision_status='published'") + selection
        + (paged && !exactPointId.isEmpty() ? QStringLiteral(" AND p.point_id=?") : QString{})
        + (paged && !text.isEmpty() ? QStringLiteral(" AND (LOCATE(LOWER(CONVERT(? USING utf8mb4)),LOWER(p.point_id))>0 OR LOCATE(LOWER(CONVERT(? USING utf8mb4)),LOWER(p.point_name))>0)") : QString{})
        + (paged ? QStringLiteral(" AND p.point_id>? ORDER BY p.point_id LIMIT 500")
                                            : QStringLiteral(" ORDER BY r.revision_number,p.point_id LIMIT 262145")));
    bindProject(pointQuery);
    if (paged && !exactPointId.isEmpty()) pointQuery.addBindValue(exactPointId.toString());
    if (paged && !text.isEmpty()) { pointQuery.addBindValue(text.toString()); pointQuery.addBindValue(text.toString()); }
    if (paged) pointQuery.addBindValue(after.isEmpty() ? QStringLiteral("") : after.toString());
    if (!pointQuery.exec()) return Result::failure(sqlFailure(pointQuery.lastError()));
    while (pointQuery.next()) {
        if (!budget()) return Result::failure(budgetError());
        const QString revision = pointQuery.value(0).toString(), id = pointQuery.value(1).toString();
        const bool current = currentRevision(revision);
        auto &item = points[id];
        item.point.pointId = id;
        if (current || (!item.current && pointQuery.value(6).toULongLong() >= item.revisionNumber)) {
            item.point.name = pointQuery.value(2).toString(); item.point.unit = pointQuery.value(3).toString();
            item.point.valueKind = pointQuery.value(4).toString(); item.point.metadataRevisionId = revision;
            item.point.metadataUnavailable = false; item.revisionNumber = pointQuery.value(6).toULongLong();
            item.current = current; item.point.sources.clear();
            item.point.historyRecording = QStringLiteral("disabled");
            item.point.stateSemantics.reset();
            if (!pointQuery.value(9).isNull() && pointQuery.value(9).toULongLong() > 1024)
                return Result::failure(failure(DbErrorCode::CapacityExceeded, QStringLiteral("RUNTIME_CATALOG_STATE_SEMANTICS_TOO_LARGE")));
            if (!pointQuery.value(8).isNull()) {
                project::SinglePointStateSemantics semantics;
                if (item.point.valueKind != u"single_point"
                    || !project::decodeSinglePointStateSemantics(pointQuery.value(8).toString().toUtf8(), &semantics))
                    return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_STATE_SEMANTICS_INVALID")));
                item.point.stateSemantics = semantics;
            }
            if (current && historyEnabled && !pointQuery.value(7).isNull()) {
                history::HistoryRecordPolicy policy;
                if (!project::decodeHistoryRecordPolicy(pointQuery.value(7).toString().toUtf8(), &policy))
                    return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_HISTORY_POLICY_INVALID")));
                item.point.historyRecording = policy.inputSource == history::HistoryInputSource::Events
                    ? QStringLiteral("events") : QStringLiteral("realtime");
            } else if (current && historyUnsupported) {
                item.point.historyRecording = QStringLiteral("unsupported");
            }
        }
        QVector<project::Iec104InputBinding> inputs;
        if (!pointQuery.value(5).isNull() && !project::decodeIec104InputBindings(pointQuery.value(5).toString().toUtf8(), &inputs))
            return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_BINDINGS_INVALID")));
        for (const auto &input : inputs) {
            const auto channel = channelRows.constFind(rowKey(revision, input.channelId));
            if (channel == channelRows.cend()) continue;
            item.point.channelKeys.insert(addChannel(channel->nodeId, input.channelId, channel->name, current));
            if (item.point.metadataRevisionId == revision)
                item.point.sources.append({channel->nodeId, input.channelId, input.bindingId, current && input.enabled && channel->enabled});
        }
        if (points.size() > MaximumDistinctPoints) return Result::failure(budgetError());
    }
    if (paged) {
        // These published sources were checked against the committed bundle at
        // preparation/commit. Runtime queries read only bounded metadata pages.
        for (auto &item : points) {
            qsizetype enabled=0;
            for (const auto &source:item.point.sources) if(source.enabled) ++enabled;
            item.point.sourceStatus=enabled==1 ? "active" : enabled>1 ? "ambiguous" : item.point.sources.isEmpty() ? "unbound" : "disabled";
            result.points.append(std::move(item.point));
        }
        // Include the complete bounded channel set so the API can stop once
        // every channel has an authorized point witness.
        for (auto it=channelRows.cbegin();it!=channelRows.cend();++it)
            addChannel(it->nodeId,it->name,it->name,true);
        result.completeChannelSet=true;
        for (const auto &channel:channels) result.channels.append(channel);
        if (result.points.size()==500) result.nextAfterPointId=result.points.last().pointId;
        return Result::success(std::move(result));
    }
    // Preflight large blobs before requesting their contents from the driver.
    QSqlQuery artifactBudget(m_impl->db);
    artifactBudget.prepare(QStringLiteral("SELECT COUNT(*),COALESCE(SUM(OCTET_LENGTH(a.model_json)),0) "
        "FROM project_node_runtime_artifacts a JOIN project_revisions r ON r.revision_id=a.revision_id "
        "WHERE r.project_id=? AND r.revision_status='published'") + selection);
    bindProject(artifactBudget);
    if (!artifactBudget.exec() || !artifactBudget.next()) return Result::failure(sqlFailure(artifactBudget.lastError()));
    if (artifactBudget.value(0).toLongLong() > MaximumArtifacts || artifactBudget.value(1).toLongLong() > MaximumArtifactBytes)
        return Result::failure(budgetError());
    QSqlQuery artifacts(m_impl->db);
    artifacts.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ a.revision_id,a.node_id,a.model_json,a.model_sha256,r.revision_number "
        "FROM project_node_runtime_artifacts a JOIN project_revisions r ON r.revision_id=a.revision_id "
        "WHERE r.project_id=? AND r.revision_status='published'") + selection + QStringLiteral(" ORDER BY r.revision_number,a.node_id"));
    bindProject(artifacts);
    if (!artifacts.exec()) return Result::failure(sqlFailure(artifacts.lastError()));
    while (artifacts.next()) {
        if (!budget()) return Result::failure(budgetError());
        const auto bytes = artifacts.value(2).toByteArray();
        integration::forward_::RuntimeCatalogModelMetadata model;
        if (!project::validateForwardRuntimeModelArtifact(bytes, artifacts.value(3).toString().toLatin1())
            || !integration::forward_::FrameworkAppRuntimeModelValidator{}.catalogMetadata(bytes, &model))
            return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_ARTIFACT_INVALID")));
        const QString revision = artifacts.value(0).toString(), node = artifacts.value(1).toString();
        const bool current = currentRevision(revision);
        QHash<QString, QString> names;
        for (const auto &channel : model.channels) names.insert(channel.channelId, channel.name);
        if (current) {
            // Artifacts replace enabled writers on this node. Disabled published inputs remain
            // configuration intent, since runtime artifacts omit bindings to disabled channels.
            for (auto &item : points)
                if (item.current) item.point.sources.removeIf([&](const auto &source) {
                    return source.nodeId == node && source.enabled;
                });
        }
        for (const auto &metadata : model.points) {
            if (!budget()) return Result::failure(budgetError());
            // Runtime-only forwarding targets are implementation points, not
            // logical SCADA points. Truly unbound logical points already came
            // from logical_points above; disabled input intent remains here.
            if (metadata.inputs.isEmpty()) continue;
            auto &item = points[metadata.pointId]; item.point.pointId = metadata.pointId;
            if (item.point.metadataUnavailable || (!item.current && (current || artifacts.value(4).toULongLong() > item.revisionNumber))) {
                item.point.name = metadata.name; item.point.unit = metadata.unit; item.point.valueKind = metadata.valueKind;
                item.point.stateSemantics.reset();
                item.point.historyRecording = QStringLiteral("unknown");
                item.point.metadataRevisionId = revision; item.point.metadataUnavailable = false;
                item.revisionNumber = artifacts.value(4).toULongLong(); item.current = current;
                item.point.sources.clear();
            }
            for (const auto &input : metadata.inputs) {
                item.point.channelKeys.insert(addChannel(node, input.channelId, names.value(input.channelId), current));
                if (current || (item.point.metadataRevisionId == revision && !item.current))
                    item.point.sources.append({node, input.channelId, input.bindingId, current && input.enabled});
            }
            if (points.size() > MaximumDistinctPoints) return Result::failure(budgetError());
        }
    }
    {
        QSqlQuery calculations(m_impl->db);calculations.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ c.revision_id,c.configuration_json,r.revision_number FROM project_calculation_configs c JOIN project_revisions r ON r.revision_id=c.revision_id WHERE r.project_id=? AND r.revision_status='published'")+selection+QStringLiteral(" ORDER BY r.revision_number LIMIT 262145"));bindProject(calculations);
        if(!calculations.exec())return Result::failure(sqlFailure(calculations.lastError()));
        qsizetype bytes=0;while(calculations.next()){if(!budget()||(bytes+=calculations.value(1).toByteArray().size())>MaximumArtifactBytes)return Result::failure(budgetError());
            project::CalculationConfiguration config;const auto revision=calculations.value(0).toString();if(!project::decodeCalculationConfiguration(calculations.value(1).toByteArray(),&config)||config.projectId!=projectId||config.revisionId!=revision)return Result::failure(failure(DbErrorCode::InvalidData,QStringLiteral("RUNTIME_CALCULATION_CONFIG_INVALID")));
            for(const auto &definition:config.definitions){auto &item=points[definition.pointId];item.point.pointId=definition.pointId;
                const auto dependencies=rules::Calculations::dependencyClosure(config,definition.pointId);if(history){for(const auto &id:dependencies)if(!item.point.calculationDependencies.contains(id))item.point.calculationDependencies.append(id);}else item.point.calculationDependencies=dependencies;
                if(currentRevision(revision)){item.current=true;item.point.calculated=true;item.point.sources.clear();item.point.historySources.insert("realtime");item.point.metadataRevisionId=revision;item.point.metadataUnavailable=false;if(item.point.name.isEmpty())item.point.name=definition.pointId;item.point.unit=definition.unit;item.point.stateSemantics.reset();item.point.valueKind=definition.valueType==rules::CalculationValueType::Boolean?QStringLiteral("single_point"):definition.valueType==rules::CalculationValueType::Int64?QStringLiteral("int64"):QStringLiteral("analog");}
                if(points.size()>MaximumDistinctPoints||!budget())return Result::failure(budgetError());
            }
        }
    }
    {
        QSqlQuery samples(m_impl->db);
        samples.prepare(QStringLiteral("SELECT /*+ MAX_EXECUTION_TIME(5000) */ point_id,'realtime' FROM history_samples WHERE project_id=? GROUP BY point_id "
            "UNION SELECT point_id,'events' FROM history_event_samples WHERE project_id=? GROUP BY point_id UNION SELECT point_id,'realtime' FROM calculated_history_samples WHERE project_id=? GROUP BY point_id LIMIT 131073"));
        samples.addBindValue(projectId.toString()); samples.addBindValue(projectId.toString()); samples.addBindValue(projectId.toString());
        if (!samples.exec()) return Result::failure(sqlFailure(samples.lastError()));
        qsizetype summaries = 0;
        while (samples.next()) {
            if (++summaries > 2 * MaximumDistinctPoints || !budget()) return Result::failure(budgetError());
            const QString id = samples.value(0).toString(); auto &item = points[id]; item.point.pointId = id;
            if (!history && item.point.metadataUnavailable) { points.remove(id); continue; }
            item.point.historySources.insert(samples.value(1).toString());
            if (item.point.metadataUnavailable) item.point.name = id;
            if (points.size() > MaximumDistinctPoints) return Result::failure(budgetError());
        }
    }
    for (auto &item : points) {
        std::sort(item.point.sources.begin(), item.point.sources.end(), [](const auto &a, const auto &b) {
            const auto left = std::tie(a.nodeId, a.channelId, a.bindingId);
            const auto right = std::tie(b.nodeId, b.channelId, b.bindingId);
            return left != right ? left < right : a.enabled > b.enabled;
        });
        item.point.sources.erase(std::unique(item.point.sources.begin(), item.point.sources.end(), [](const auto &a, const auto &b) {
            return a.nodeId == b.nodeId && a.channelId == b.channelId && a.bindingId == b.bindingId;
        }), item.point.sources.end());
        qsizetype enabled = 0;
        for (const auto &source : item.point.sources) if (source.enabled) ++enabled;
        item.point.sourceStatus = item.point.calculated?QStringLiteral("calculated"):!item.current ? QStringLiteral("archived")
            : enabled > 1 ? QStringLiteral("ambiguous") : enabled == 1 ? QStringLiteral("active")
            : item.point.sources.isEmpty() ? QStringLiteral("unbound") : QStringLiteral("disabled");
        result.points.append(std::move(item.point));
    }
    for (const auto &channel : channels) result.channels.append(channel);
    return Result::success(std::move(result));
}
}
