#include "../infrastructure/MySqlDriverRegistration.h"
#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/project/EngineeringSourceOrder.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"

#include <QDeadlineTimer>
#include <QCryptographicHash>
#include <QMap>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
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
struct SourceOrderFilter {QString name;QString kind;QSet<QString> channelKeys;};
struct SourceOrderCache { QMutex mutex; QString key; QStringList ids; QHash<QString,int> positions; QHash<QString,SourceOrderFilter> filters; };
SourceOrderCache sourceOrderCache;
struct DestinationCache { QMutex mutex; QString key; QSet<QString> points; };
DestinationCache destinationCache;
// Only a pure projection of exact setup bytes is cached. In particular, neither
// the active revision, point-count gate nor authorization is cached here.
struct HistorySettings { bool enabled=false, unsupported=false, central=false, selectedHistory=false; };
struct HistorySettingsCache {
    QMutex mutex;
    QHash<QByteArray,HistorySettings> entries;
    QList<QByteArray> order;
    std::optional<HistorySettings> find(const QByteArray &key) {
        QMutexLocker lock(&mutex);
        const auto found=entries.constFind(key);
        if(found==entries.cend())return {};
        order.removeAll(key);order.append(key);
        return *found;
    }
    void insert(const QByteArray &key,HistorySettings value) {
        QMutexLocker lock(&mutex);
        if(entries.contains(key))return;
        if(order.size()>=32)entries.remove(order.takeFirst());
        entries.insert(key,value);order.append(key);
    }
};
HistorySettingsCache historySettingsCache;
QString rowKey(QStringView revision, QStringView channel)
{ return revision.toString() + QChar{0x1f} + channel.toString(); }
}
class MySqlRuntimeCatalogRepository::Impl {
public:
    QString name;
    QSqlDatabase db;
    ThreadBoundResource owner;
    // One repository is owned by one HTTP request. Reuse the setup digest
    // during a paged scan, then verify it again before returning the response.
    struct SetupStamp { bool present = false; QByteArray digest; qlonglong bytes = 0; };
    QHash<QString, SetupStamp> pagedSetups;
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
    query.finish();
    const auto setupStamp = m_impl->pagedSetups.constFind(baseline.activeRevisionId);
    if (setupStamp != m_impl->pagedSetups.cend()) {
        QSqlQuery setting(m_impl->db);
        setting.prepare(QStringLiteral("SELECT SHA2(setup_json,256),OCTET_LENGTH(setup_json) FROM project_engineering_setups WHERE revision_id=?"));
        setting.addBindValue(baseline.activeRevisionId);
        if (!setting.exec()) return DbResult<void>::failure(sqlFailure(setting.lastError()));
        const bool present=setting.next();
        if (present != setupStamp->present || (present && (setting.value(0).toByteArray() != setupStamp->digest
            || setting.value(1).toLongLong() != setupStamp->bytes)))
            return DbResult<void>::failure(failure(DbErrorCode::Conflict, QStringLiteral("RUNTIME_CATALOG_CHANGED")));
    }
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
DbResult<project::RuntimeCatalogSnapshot> MySqlRuntimeCatalogRepository::sourcePage(QStringView projectId, QStringView after, QStringView text, QStringView pointKind, QStringView channelKey, QStringView destinationId)
{ return readSourcePage(projectId,after,text,pointKind,channelKey,destinationId,false); }
DbResult<project::RuntimeCatalogSnapshot> MySqlRuntimeCatalogRepository::sourceIndexPage(QStringView projectId, QStringView after, QStringView text, QStringView pointKind, QStringView channelKey, QStringView destinationId)
{ return readSourcePage(projectId,after,text,pointKind,channelKey,destinationId,true); }
DbResult<project::RuntimeCatalogSnapshot> MySqlRuntimeCatalogRepository::readSourcePage(QStringView projectId, QStringView after, QStringView text, QStringView pointKind, QStringView channelKey, QStringView destinationId, bool indexOnly)
{
    using Result=DbResult<project::RuntimeCatalogSnapshot>;
    const auto access=m_impl->owner.verifyAccess(u"runtime-catalog");
    if(!access) return Result::failure(access.error());
    QSqlQuery projectQuery(m_impl->db);
    projectQuery.prepare("SELECT project_id,name,project_status,active_revision_id,row_version FROM projects WHERE project_id=?");
    projectQuery.addBindValue(projectId.toString());
    if(!projectQuery.exec()) return Result::failure(sqlFailure(projectQuery.lastError()));
    if(!projectQuery.next()) return Result::failure(failure(DbErrorCode::NotFound,"RUNTIME_PROJECT_NOT_FOUND"));
    const auto baseline=projectRow(projectQuery);projectQuery.finish();
    if(baseline.status!=project::ProjectStatus::Active || baseline.activeRevisionId.isEmpty()) {
        project::RuntimeCatalogSnapshot empty;empty.project=baseline;return Result::success(std::move(empty));
    }
    QSqlQuery bundle(m_impl->db);bundle.prepare("SELECT 1 FROM project_runtime_bundles WHERE revision_id=? LIMIT 1");bundle.addBindValue(baseline.activeRevisionId);
    if(!bundle.exec())return Result::failure(sqlFailure(bundle.lastError()));
    const bool partitioned=bundle.next();bundle.finish();
    const auto key=m_impl->db.hostName()+QChar(31)+QString::number(m_impl->db.port())+QChar(31)+m_impl->db.databaseName()+QChar(31)+baseline.projectId+QChar(31)+baseline.activeRevisionId+QChar(31)+QString::number(baseline.rowVersion)+QChar(31)+QString::number(partitioned);
    QStringList order;QHash<QString,int> positions;QHash<QString,SourceOrderFilter> filters;
    {QMutexLocker lock(&sourceOrderCache.mutex);if(sourceOrderCache.key==key){order=sourceOrderCache.ids;positions=sourceOrderCache.positions;filters=sourceOrderCache.filters;}}
    if(order.isEmpty()) {
        QSqlQuery setupQuery(m_impl->db);
        setupQuery.prepare("SELECT setup_json FROM project_engineering_setups WHERE revision_id=?");setupQuery.addBindValue(baseline.activeRevisionId);
        if(!setupQuery.exec())return Result::failure(sqlFailure(setupQuery.lastError()));
        QJsonObject setup,origins;
        if(setupQuery.next()) {
            QJsonParseError error;const auto doc=QJsonDocument::fromJson(setupQuery.value(0).toByteArray(),&error);
            if(error.error!=QJsonParseError::NoError||!doc.isObject())return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_SETUP_INVALID"));
            setup=doc.object();origins=setup.value("generated").toObject().value("origins").toObject();
        }
        setupQuery.finish();
        QSqlQuery baselineQuery(m_impl->db);
        baselineQuery.prepare("SELECT point_id,origin_json FROM project_engineering_point_baselines WHERE revision_id=? ORDER BY point_id LIMIT 200001");
        baselineQuery.addBindValue(baseline.activeRevisionId);
        if(!baselineQuery.exec())return Result::failure(sqlFailure(baselineQuery.lastError()));
        int count=0;
        while(baselineQuery.next()) {
            if(++count>MaximumDistinctPoints)return Result::failure(failure(DbErrorCode::CapacityExceeded,"SOURCE_ORDER_BUDGET_EXCEEDED"));
            QJsonParseError error;const auto doc=QJsonDocument::fromJson(baselineQuery.value(1).toByteArray(),&error);
            if(error.error!=QJsonParseError::NoError||!doc.isObject())return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_ORIGIN_INVALID"));
            origins.insert(baselineQuery.value(0).toString(),doc.object());
        }
        baselineQuery.finish();
        QHash<QString,QString> channelNodes;
        QSqlQuery channelQuery(m_impl->db);channelQuery.prepare("SELECT channel_id,node_id FROM project_channels WHERE revision_id=?");channelQuery.addBindValue(baseline.activeRevisionId);
        if(!channelQuery.exec())return Result::failure(sqlFailure(channelQuery.lastError()));
        while(channelQuery.next())channelNodes.insert(channelQuery.value(0).toString(),channelQuery.value(1).toString());
        QSqlQuery ids(m_impl->db);
        ids.prepare("SELECT point_id,point_name,point_type,iec104_inputs FROM logical_points WHERE revision_id=? ORDER BY point_id LIMIT 200001");ids.addBindValue(baseline.activeRevisionId);
        if(!ids.exec())return Result::failure(sqlFailure(ids.lastError()));
        QStringList pointIds;
        while(ids.next()){
            const auto id=ids.value(0).toString();pointIds.append(id);if(pointIds.size()>MaximumDistinctPoints)return Result::failure(failure(DbErrorCode::CapacityExceeded,"SOURCE_ORDER_BUDGET_EXCEEDED"));
            const auto type=ids.value(2).toString();SourceOrderFilter filter{ids.value(1).toString(),type==u"single_point"||type==u"double_point"?QStringLiteral("signal"):type==u"analog"?QStringLiteral("measurement"):QStringLiteral("other"),{}};
            QVector<project::Iec104InputBinding> inputs;
            if(!ids.value(3).isNull()&&!project::decodeIec104InputBindings(ids.value(3).toString().toUtf8(),&inputs))return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_BINDINGS_INVALID"));
            for(const auto &input:inputs){const auto node=channelNodes.constFind(input.channelId);if(node!=channelNodes.cend())filter.channelKeys.insert(project::runtimeCatalogChannelKey(*node,input.channelId));}
            filters.insert(id,std::move(filter));
        }
        if(!partitioned){
            QSqlQuery calculation(m_impl->db);calculation.prepare("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=?");calculation.addBindValue(baseline.activeRevisionId);
            if(!calculation.exec())return Result::failure(sqlFailure(calculation.lastError()));
            if(calculation.next()){
                project::CalculationConfiguration config;
                if(!project::decodeCalculationConfiguration(calculation.value(0).toByteArray(),&config)||config.projectId!=baseline.projectId||config.revisionId!=baseline.activeRevisionId)return Result::failure(failure(DbErrorCode::InvalidData,"RUNTIME_CALCULATION_CONFIG_INVALID"));
                for(const auto &definition:config.definitions){
                    const auto id=definition.pointId;if(!filters.contains(id)){pointIds.append(id);filters.insert(id,{id,{}, {}});}
                    auto &filter=filters[id];filter.channelKeys.clear();if(filter.name.isEmpty())filter.name=id;
                    filter.kind=definition.valueType==rules::CalculationValueType::Boolean?QStringLiteral("signal"):definition.valueType==rules::CalculationValueType::Int64?QStringLiteral("other"):QStringLiteral("measurement");
                    if(pointIds.size()>MaximumDistinctPoints)return Result::failure(failure(DbErrorCode::CapacityExceeded,"SOURCE_ORDER_BUDGET_EXCEEDED"));
                }
            }
        }
        const auto computed=project::engineeringSourceOrder(setup,origins,pointIds);
        if(!computed)return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_INPUT_INVALID"));
        order=*computed;for(int i=0;i<order.size();++i)positions.insert(order[i],i);
        auto verified=verifyBaseline(baseline);if(!verified)return Result::failure(verified.error());
        {QMutexLocker lock(&sourceOrderCache.mutex);sourceOrderCache.key=key;sourceOrderCache.ids=order;sourceOrderCache.positions=positions;sourceOrderCache.filters=filters;}
    }
    QSet<QString> destinationPoints;
    if (!destinationId.isEmpty()) {
        const auto destinationKey=key+QChar(31)+destinationId.toString();
        bool cached=false;
        {QMutexLocker lock(&destinationCache.mutex);if(destinationCache.key==destinationKey){destinationPoints=destinationCache.points;cached=true;}}
        if(!cached) {
            QSqlQuery size(m_impl->db);size.prepare("SELECT OCTET_LENGTH(configuration_json) FROM project_forwarding_configs WHERE revision_id=?");size.addBindValue(baseline.activeRevisionId);
            if(!size.exec())return Result::failure(sqlFailure(size.lastError()));
            if(!size.next())return Result::failure(failure(DbErrorCode::NotFound,"RUNTIME_FORWARDING_NOT_FOUND"));
            if(size.value(0).toLongLong()>project::MaximumForwardingConfigurationBytes)return Result::failure(failure(DbErrorCode::CapacityExceeded,"RUNTIME_FORWARDING_BUDGET_EXCEEDED"));
            size.finish();
            QSqlQuery configQuery(m_impl->db);configQuery.prepare("SELECT configuration_json FROM project_forwarding_configs WHERE revision_id=?");configQuery.addBindValue(baseline.activeRevisionId);
            if(!configQuery.exec())return Result::failure(sqlFailure(configQuery.lastError()));
            project::ForwardingConfiguration config;
            if(!configQuery.next()||!project::decodeForwardingConfiguration(configQuery.value(0).toByteArray(),&config)||config.projectId!=baseline.projectId)
                return Result::failure(failure(DbErrorCode::InvalidData,"RUNTIME_FORWARDING_CONFIG_INVALID"));
            configQuery.finish();
            if(std::none_of(config.destinations.cbegin(),config.destinations.cend(),[&](const auto &d){return d.destinationId==destinationId;}))
                return Result::failure(failure(DbErrorCode::NotFound,"RUNTIME_FORWARDING_DESTINATION_NOT_FOUND"));
            for(const auto &mapping:config.mappings)if(mapping.destinationId==destinationId)destinationPoints.insert(mapping.sourcePointId);
            QVector<project::ForwardingIec104Range> ranges;
            for(const auto &range:config.iec104Ranges)if(range.destinationId==destinationId)ranges.append(range);
            if(!ranges.isEmpty()) {
                QSqlQuery inputs(m_impl->db);inputs.prepare("SELECT point_id,iec104_inputs FROM logical_points WHERE revision_id=? ORDER BY point_id LIMIT 200001");inputs.addBindValue(baseline.activeRevisionId);
                if(!inputs.exec())return Result::failure(sqlFailure(inputs.lastError()));
                int count=0;
                while(inputs.next()) {
                    if(++count>MaximumDistinctPoints)return Result::failure(failure(DbErrorCode::CapacityExceeded,"RUNTIME_FORWARDING_POINT_BUDGET_EXCEEDED"));
                    QVector<project::Iec104InputBinding> bindings;
                    if(!inputs.value(1).isNull()&&!project::decodeIec104InputBindings(inputs.value(1).toString().toUtf8(),&bindings))return Result::failure(failure(DbErrorCode::InvalidData,"RUNTIME_FORWARDING_BINDINGS_INVALID"));
                    bool matched=false;
                    for(const auto &binding:bindings){for(const auto &range:ranges)if(binding.channelId==range.sourceChannelId&&binding.typeId==range.sourceTypeId&&binding.ioa>=range.firstInputIoa&&binding.ioa<=range.lastInputIoa){matched=true;break;}if(matched)break;}
                    if(matched)destinationPoints.insert(inputs.value(0).toString());
                }
            }
            auto verified=verifyBaseline(baseline);if(!verified)return Result::failure(verified.error());
            {QMutexLocker lock(&destinationCache.mutex);destinationCache.key=destinationKey;destinationCache.points=destinationPoints;}
        }
    }
    int start=0;
    if(!after.isEmpty()){const auto it=positions.constFind(after.toString());if(it==positions.cend())return Result::failure(failure(DbErrorCode::Conflict,"SOURCE_ORDER_CURSOR_INVALID"));start=*it+1;}
    QStringList selected;selected.reserve(501);
    for(int i=start;i<order.size();++i){
        const auto &id=order[i];const auto filter=filters.constFind(id);
        if(filter==filters.cend())return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_FILTER_INVALID"));
        if(!text.isEmpty()&&!id.contains(text,Qt::CaseInsensitive)&&!filter->name.contains(text,Qt::CaseInsensitive))continue;
        if(!pointKind.isEmpty()&&filter->kind!=pointKind)continue;
        if(!channelKey.isEmpty()&&!filter->channelKeys.contains(channelKey.toString()))continue;
        if(!destinationId.isEmpty()&&!destinationPoints.contains(id))continue;
        selected.append(id);if(selected.size()>500)break;
    }
    const bool more=selected.size()>500;if(more)selected.removeLast();
    // Calculated points require their full dependency closure for authorization.
    // Use the lightweight projection only when no calculation artifact exists;
    // otherwise preserve the normal, dependency-aware snapshot path.
    if(indexOnly && partitioned) {
        QSqlQuery calculation(m_impl->db);
        calculation.prepare("SELECT 1 FROM project_calculation_configs WHERE revision_id=? LIMIT 1");
        calculation.addBindValue(baseline.activeRevisionId);
        if(!calculation.exec())return Result::failure(sqlFailure(calculation.lastError()));
        if(!calculation.next()) {
            project::RuntimeCatalogSnapshot result;result.project=baseline;
            for(const auto &id:selected) {
                const auto it=filters.constFind(id);
                if(it==filters.cend())return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_FILTER_INVALID"));
                project::RuntimeCatalogPoint point;point.pointId=id;point.name=it->name;point.channelKeys=it->channelKeys;
                point.valueKind=it->kind==u"signal"?QStringLiteral("single_point"):it->kind==u"measurement"?QStringLiteral("analog"):QStringLiteral("unknown");
                result.points.append(std::move(point));
            }
            result.nextAfterPointId=more?selected.last():QString{};
            auto verified=verifyBaseline(baseline);if(!verified)return Result::failure(verified.error());
            return Result::success(std::move(result));
        }
    }
    // Legacy artifacts still supply authoritative names/sources and calculated
    // dependency closures. Restrict their projection to this page rather than
    // materializing all logical points for every 100/400-row browser request.
    auto page=readSnapshot(projectId,project::RuntimeCatalogPurpose::Realtime,partitioned,{}, {}, {},&selected);
    if(!page)return page;
    if(page.value().project.activeRevisionId!=baseline.activeRevisionId||page.value().project.rowVersion!=baseline.rowVersion)return Result::failure(failure(DbErrorCode::Conflict,"RUNTIME_CATALOG_CHANGED"));
    auto result=page.takeValue();
    QHash<QString,project::RuntimeCatalogPoint> byId;
    for(auto &point:result.points){const auto id=point.pointId;byId.insert(id,std::move(point));}
    result.points.clear();
    for(const auto &id:selected){auto found=byId.find(id);if(found==byId.end())return Result::failure(failure(DbErrorCode::InvalidData,"SOURCE_ORDER_POINT_MISSING"));result.points.append(std::move(found.value()));}
    result.nextAfterPointId=more?selected.last():QString{};
    return Result::success(std::move(result));
}
DbResult<project::RuntimeCatalogSnapshot> MySqlRuntimeCatalogRepository::readSnapshot(
    QStringView projectId, project::RuntimeCatalogPurpose purpose, bool paged, QStringView after, QStringView text, QStringView exactPointId, const QStringList *pointIds)
{
    using Result = DbResult<project::RuntimeCatalogSnapshot>;
    const auto access = m_impl->owner.verifyAccess(u"runtime-catalog");
    if (!access) return Result::failure(access.error());
    QSqlQuery isolation(m_impl->db);
    if (!isolation.exec(QStringLiteral("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ"))
        || !isolation.exec(QStringLiteral("START TRANSACTION WITH CONSISTENT SNAPSHOT")))
        return Result::failure(sqlFailure(isolation.lastError()));
    struct ReadEnd { QSqlDatabase &db; ~ReadEnd() { db.rollback(); } } end{m_impl->db};
    // Leave room for both the logical rows and their published model metadata
    // in large legacy projects; the enclosing HTTP task retains its own limit.
    QDeadlineTimer deadline(18000);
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
    // Hash the current bytes without parsing the large original point tables in
    // MySQL on every request. A cold projection is decoded once in this RR view.
    bool historyEnabled=false;
    bool historyUnsupported=false, centralHistory=false, selectedHistory=false;
    if (!result.project.activeRevisionId.isEmpty()) {
        QByteArray digest;
        qlonglong bytes = 0;
        bool haveSetting = false;
        const auto cached=m_impl->pagedSetups.constFind(result.project.activeRevisionId);
        if (paged && cached != m_impl->pagedSetups.cend()) {
            digest = cached->digest;
            bytes = cached->bytes;
            haveSetting = cached->present;
        } else {
            QSqlQuery setting(m_impl->db);
            setting.prepare(QStringLiteral("SELECT SHA2(setup_json,256),OCTET_LENGTH(setup_json) FROM project_engineering_setups WHERE revision_id=?"));
            setting.addBindValue(result.project.activeRevisionId);
            if (!setting.exec()) return Result::failure(sqlFailure(setting.lastError()));
            if (setting.next()) { digest=setting.value(0).toByteArray(); bytes=setting.value(1).toLongLong(); haveSetting=true; }
        }
        if (haveSetting) {
            if(bytes<1 || bytes>project::MaximumEngineeringSetupBytes || digest.size()!=64)
                return Result::failure(failure(DbErrorCode::InvalidData,"HISTORY_SWITCH_INVALID"));
            auto settings=historySettingsCache.find(digest);
            if(!settings) {
                QSqlQuery content(m_impl->db);
                content.prepare("SELECT setup_json FROM project_engineering_setups WHERE revision_id=?");
                content.addBindValue(result.project.activeRevisionId);
                if(!content.exec())return Result::failure(sqlFailure(content.lastError()));
                if(!content.next())return Result::failure(failure(DbErrorCode::Conflict,"RUNTIME_CATALOG_CHANGED"));
                const auto json=content.value(0).toByteArray();
                QJsonParseError error;const auto document=QJsonDocument::fromJson(json,&error);
                if(json.size()!=bytes || QCryptographicHash::hash(json,QCryptographicHash::Sha256).toHex()!=digest
                    || error.error!=QJsonParseError::NoError || !document.isObject())
                    return Result::failure(failure(DbErrorCode::InvalidData,"HISTORY_SWITCH_INVALID"));
                const auto object=document.object();const auto scheme=object.value("scheme").toString();
                HistorySettings value;value.central=scheme==u"central";value.selectedHistory=value.central||scheme==u"auxiliary";value.unsupported=scheme==u"forward";
                value.enabled=!value.unsupported&&(scheme==u"auxiliary"||value.central);
                const auto flag=object.value("historyRecordingEnabled");
                if(!value.unsupported && !flag.isUndefined()) {
                    if(!flag.isBool())return Result::failure(failure(DbErrorCode::InvalidData,"HISTORY_SWITCH_INVALID"));
                    value.enabled=flag.toBool();
                }
                historySettingsCache.insert(digest,value);settings=value;
            }
            historyEnabled=settings->enabled;historyUnsupported=settings->unsupported;centralHistory=settings->central;selectedHistory=settings->selectedHistory;
        }
        if (paged) m_impl->pagedSetups.insert(result.project.activeRevisionId, {haveSetting,digest,bytes});
        if (historyEnabled) {
            // Both SCADA businesses count selected policies; auxiliary source semantics stay intact.
            QSqlQuery size(m_impl->db);
            size.prepare(selectedHistory ? QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? AND history_policy IS NOT NULL LIMIT 1 OFFSET ?")
                                        : QStringLiteral("SELECT 1 FROM logical_points WHERE revision_id=? LIMIT 1 OFFSET ?"));
            size.addBindValue(result.project.activeRevisionId);
            size.addBindValue(history::MaximumHistoryPoints);
            if (!size.exec()) return Result::failure(sqlFailure(size.lastError()));
            if (size.next()) { historyEnabled=false; historyUnsupported=true; }
            if (size.lastError().isValid()) return Result::failure(sqlFailure(size.lastError()));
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
        + (pointIds ? (pointIds->isEmpty()?QStringLiteral(" AND 1=0"):QStringLiteral(" AND p.point_id IN (")+QStringLiteral("?,").repeated(pointIds->size()).chopped(1)+QStringLiteral(")")) + QStringLiteral(" ORDER BY p.point_id LIMIT 500")
          : paged ? QStringLiteral(" AND p.point_id>? ORDER BY p.point_id LIMIT 500")
                                            : QStringLiteral(" ORDER BY r.revision_number,p.point_id LIMIT 262145")));
    bindProject(pointQuery);
    if (paged && !exactPointId.isEmpty()) pointQuery.addBindValue(exactPointId.toString());
    if (paged && !text.isEmpty()) { pointQuery.addBindValue(text.toString()); pointQuery.addBindValue(text.toString()); }
    if(pointIds){for(const auto &id:*pointIds)pointQuery.addBindValue(id);}
    else if (paged) pointQuery.addBindValue(after.isEmpty() ? QStringLiteral("") : after.toString());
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
                if (!project::decodeSinglePointStateSemantics(pointQuery.value(8).toString().toUtf8(), &semantics))
                    return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_STATE_SEMANTICS_INVALID")));
                const bool explicitValues=!semantics.openValue.isEmpty()||!semantics.closedValue.isEmpty();
                if((item.point.valueKind==u"single_point"&&explicitValues)
                   || (item.point.valueKind==u"double_point"&&(!explicitValues||!((semantics.openValue=="off"&&semantics.closedValue=="on")||(semantics.openValue=="on"&&semantics.closedValue=="off"))))
                   || (item.point.valueKind==u"enumeration"&&!explicitValues)
                   || (item.point.valueKind!=u"single_point"&&item.point.valueKind!=u"double_point"&&item.point.valueKind!=u"enumeration"))
                    return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_STATE_SEMANTICS_INVALID")));
                item.point.stateSemantics = semantics;
            }
            if (current && historyEnabled && !pointQuery.value(7).isNull()) {
                history::HistoryRecordPolicy policy;
                if (!project::decodeHistoryRecordPolicy(pointQuery.value(7).toString().toUtf8(), &policy))
                    return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("RUNTIME_CATALOG_HISTORY_POLICY_INVALID")));
                item.point.historyRecording = !centralHistory && policy.inputSource == history::HistoryInputSource::Events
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
    const QSet<QString> selectedPoints=pointIds?QSet<QString>(pointIds->cbegin(),pointIds->cend()):QSet<QString>{};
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
        // Verify the stored digest and use the same computed hash for the
        // content-addressed projection cache. The decoder also validates the
        // JSON object and schema, avoiding a second full parse.
        const auto digest = artifacts.value(3).toString().toLatin1();
        if (bytes.isEmpty() || bytes.size() > project::MaximumForwardRuntimeModelBytes
            || !integration::forward_::FrameworkAppRuntimeModelValidator{}.catalogMetadataVerified(bytes, digest, &model))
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
            if(pointIds && !selectedPoints.contains(metadata.pointId))continue;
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
        qsizetype bytes=0;while(calculations.next()){if(!budget()||(bytes+=calculations.value(1).toByteArray().size())>MaximumCalculationBytes)return Result::failure(budgetError());
            project::CalculationConfiguration config;const auto revision=calculations.value(0).toString();if(!project::decodeCalculationConfiguration(calculations.value(1).toByteArray(),&config)||config.projectId!=projectId||config.revisionId!=revision)return Result::failure(failure(DbErrorCode::InvalidData,QStringLiteral("RUNTIME_CALCULATION_CONFIG_INVALID")));
            const auto plan=rules::Calculations::prepare(config);if(!plan)return Result::failure(budgetError());
            for(const auto &definition:config.definitions){if(pointIds&&!selectedPoints.contains(definition.pointId))continue;auto &item=points[definition.pointId];item.point.pointId=definition.pointId;
                const auto dependencies=plan->dependencyClosure(definition.pointId);if(history){for(const auto &id:dependencies)if(!item.point.calculationDependencies.contains(id))item.point.calculationDependencies.append(id);}else item.point.calculationDependencies=dependencies;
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
