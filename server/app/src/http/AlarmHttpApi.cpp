#include "powercommscada/app/ForwardChannelStateMonitor.h"
#include "powercommscada/app/AlarmHttpApi.h"
#include <QCryptographicHash>
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryAnchorRepository.h"
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMutexLocker>
#include <QPromise>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QUrlQuery>
#include <limits>

namespace powercommscada::app {
using namespace session_http;
namespace {
using persistence::DbResult;
bool validId(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
bool version(QStringView value, quint64 *output)
{
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]{0,19})\\z"));
    if (!pattern.matchView(value).hasMatch()) return false;
    bool okay = false; *output = value.toString().toULongLong(&okay); return okay;
}
struct Query {
    QString projectId, revisionId, ruleId, pointId, occurrenceId, acknowledgementId;
    quint64 expectedRule = 0, expectedRevision = 0, expectedState = 0, afterOrdinal = 0, startOrdinal = 0, endOrdinal = 0;
    qsizetype limit = 100;
    alarm::AlarmRuleRecord record;
    alarm::AlarmTransitionQuery historyQuery;
    QString reason;quint64 durationSeconds=0;bool ruleScope=false;
};
std::optional<Query> parseHistory(const transport::HttpRequest &request)
{
    if(request.method!=QStringLiteral("GET") || !request.body.isEmpty() || request.query.size()>1500)return std::nullopt;
    Query result;
    auto &query=result.historyQuery;
    QSet<QString> seen;
    static const QRegularExpression seconds(QStringLiteral("\\A(0|-?[1-9][0-9]{0,18})\\z"));
    for(const auto &field:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){
        if(seen.contains(field.first))return std::nullopt;seen.insert(field.first);
        if(field.first==QStringLiteral("projectId") || field.first==QStringLiteral("pointId") || field.first==QStringLiteral("configRevision") || field.first==QStringLiteral("ruleId")){
            if(!validId(field.second))return std::nullopt;
            if(field.first==QStringLiteral("projectId"))query.projectId=field.second;
            else if(field.first==QStringLiteral("pointId"))query.pointId=field.second;
            else if(field.first==QStringLiteral("configRevision"))query.configRevision=field.second;
            else query.ruleId=field.second;
        }else if(field.first==QStringLiteral("fromSeconds") || field.first==QStringLiteral("throughSeconds")){
            if(!seconds.match(field.second).hasMatch())return std::nullopt;
            bool okay=false;const auto value=field.second.toLongLong(&okay);if(!okay)return std::nullopt;
            (field.first==QStringLiteral("fromSeconds")?query.from:query.through).seconds=value;
        }else if(field.first==QStringLiteral("fromNanos") || field.first==QStringLiteral("throughNanos")){
            quint64 value=0;if(!version(field.second,&value) || value>=1000000000)return std::nullopt;
            (field.first==QStringLiteral("fromNanos")?query.from:query.through).nanos=quint32(value);
        }else if(field.first==QStringLiteral("timeBasis")){
            if(field.second==QStringLiteral("processed"))query.timeBasis=alarm::AlarmHistoryTimeBasis::Processed;
            else if(field.second==QStringLiteral("received"))query.timeBasis=alarm::AlarmHistoryTimeBasis::Received;
            else return std::nullopt;
        }else if(field.first==QStringLiteral("transitionKind")){
            if(field.second==QStringLiteral("activated"))query.kind=alarm::AlarmTransitionKind::Activated;
            else if(field.second==QStringLiteral("recovered"))query.kind=alarm::AlarmTransitionKind::Recovered;
            else if(field.second==QStringLiteral("acknowledged"))query.kind=alarm::AlarmTransitionKind::Acknowledged;
            else return std::nullopt;
        }else if(field.first==QStringLiteral("afterOrdinal")){
            if(!version(field.second,&query.afterOrdinal))return std::nullopt;
        }else if(field.first==QStringLiteral("limit")){
            quint64 value=0;if(!version(field.second,&value) || !value || value>quint64(alarm::MaximumAlarmHistoryPageRows))return std::nullopt;query.limit=qsizetype(value);
        }else return std::nullopt;
    }
    for(const auto &required:{QStringLiteral("projectId"),QStringLiteral("pointId"),QStringLiteral("fromSeconds"),QStringLiteral("fromNanos"),QStringLiteral("throughSeconds"),QStringLiteral("throughNanos")})if(!seen.contains(required))return std::nullopt;
    if(!alarm::validateAlarmTransitionQuery(query))return std::nullopt;
    result.projectId=query.projectId;result.pointId=query.pointId;return result;
}
std::optional<Query> parse(const transport::HttpRequest &request, bool draft, bool save, bool events, bool ack, bool recovery, bool replay, bool shelve=false, bool maintenance=false)
{
    Query result;
    if(replay && request.method!=QStringLiteral("GET"))return std::nullopt;
    if (save || ack) {
        if(shelve && request.method!=QStringLiteral("POST"))return std::nullopt;
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty()
            || request.body.size() > AlarmHttpApi::MaximumBodyBytes) return std::nullopt;
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(request.body, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
        const auto object = document.object();
        QSet<QString> keys = save ? QSet<QString>{QStringLiteral("schemaVersion"),QStringLiteral("projectId"),QStringLiteral("revisionId"),QStringLiteral("expectedRevisionRowVersion"),QStringLiteral("expectedRuleRowVersion"),QStringLiteral("enabled"),QStringLiteral("rule")}
            : QSet<QString>{QStringLiteral("schemaVersion"),QStringLiteral("projectId"),QStringLiteral("ruleId"),QStringLiteral("occurrenceId"),QStringLiteral("acknowledgementId"),QStringLiteral("expectedRowVersion")};
        if(maintenance){keys.insert("scope");if(object["scope"]!="rule")return std::nullopt;result.ruleScope=true;}
        if(shelve){
            keys.insert("durationSeconds");keys.insert("reason");
            const auto duration=object["durationSeconds"].toDouble(-1);
            if(!object["durationSeconds"].isDouble()||duration<0||duration>86400||duration!=quint64(duration)||!object["reason"].isString())return std::nullopt;
            result.durationSeconds=quint64(duration);result.reason=object["reason"].toString();
            alarm::AlarmShelving test{"occurrence","operation","operator",result.reason,{0,0},{qint64(result.durationSeconds),0}};
            if(!alarm::validateAlarmShelving(test))return std::nullopt;
        }
        if (object.size() != keys.size() || object.value(QStringLiteral("schemaVersion")) != QJsonValue(maintenance?2:1)) return std::nullopt;
        for (auto it = object.begin(); it != object.end(); ++it) if (!keys.contains(it.key())) return std::nullopt;
        result.projectId = object.value(QStringLiteral("projectId")).toString();
        if (save) {
            result.revisionId = object.value(QStringLiteral("revisionId")).toString();
            if (!object.value(QStringLiteral("enabled")).isBool() || !object.value(QStringLiteral("rule")).isObject()
                || !object.value(QStringLiteral("expectedRuleRowVersion")).isString()
                || !object.value(QStringLiteral("expectedRevisionRowVersion")).isString()
                || !version(object.value(QStringLiteral("expectedRuleRowVersion")).toString(), &result.expectedRule)
                || !version(object.value(QStringLiteral("expectedRevisionRowVersion")).toString(), &result.expectedRevision)
                || !result.expectedRevision || result.expectedRevision == std::numeric_limits<quint64>::max()
                || result.expectedRule == std::numeric_limits<quint64>::max()) return std::nullopt;
            result.record.enabled = object.value(QStringLiteral("enabled")).toBool();
            if (!alarm::decodeAlarmRule(QJsonDocument(object.value(QStringLiteral("rule")).toObject()).toJson(QJsonDocument::Compact), &result.record.rule)
                || result.record.rule.projectId != result.projectId || result.record.rule.configRevision != result.revisionId) return std::nullopt;
            result.ruleId = result.record.rule.ruleId; result.record.rowVersion = result.expectedRule + 1;
        } else {
            result.ruleId = object.value(QStringLiteral("ruleId")).toString();
            result.occurrenceId = object.value(QStringLiteral("occurrenceId")).toString();
            result.acknowledgementId = object.value(QStringLiteral("acknowledgementId")).toString();
            if ((maintenance&&result.occurrenceId!=result.ruleId) || !validId(result.occurrenceId) || !validId(result.acknowledgementId)
                || !object.value(QStringLiteral("expectedRowVersion")).isString()
                || !version(object.value(QStringLiteral("expectedRowVersion")).toString(), &result.expectedState)
                || !result.expectedState || result.expectedState == std::numeric_limits<quint64>::max()) return std::nullopt;
        }
    } else {
        if (!request.body.isEmpty() || request.query.size() > 650) return std::nullopt;
        QSet<QString> seen;
        for (const auto &field : QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
            if (seen.contains(field.first)) return std::nullopt; seen.insert(field.first);
            if (field.first == QStringLiteral("projectId")) result.projectId = field.second;
            else if (draft && field.first == QStringLiteral("revisionId")) result.revisionId = field.second;
            else if ((recovery || replay) && field.first == QStringLiteral("pointId")) result.pointId = field.second;
            else if (!draft && !recovery && !replay && field.first == QStringLiteral("ruleId")) result.ruleId = field.second;
            else if (replay && field.first == QStringLiteral("startOrdinal")) { if(!version(field.second,&result.startOrdinal) || !result.startOrdinal)return std::nullopt;continue; }
            else if (replay && field.first == QStringLiteral("endOrdinal")) { if(!version(field.second,&result.endOrdinal) || !result.endOrdinal)return std::nullopt;continue; }
            else if ((events || recovery) && field.first == QStringLiteral("afterOrdinal")) { if (!version(field.second, &result.afterOrdinal)) return std::nullopt; continue; }
            else if ((events || recovery) && field.first == QStringLiteral("limit")) { quint64 limit = 0; if (!version(field.second, &limit) || !limit || limit > 100) return std::nullopt; result.limit = qsizetype(limit); continue; }
            else return std::nullopt;
            if (!validId(field.second)) return std::nullopt;
        }
    }
    if (!validId(result.projectId) || (draft && !validId(result.revisionId))
        || ((recovery || replay) && !validId(result.pointId)) || (replay && (!result.startOrdinal || result.startOrdinal>=result.endOrdinal))
        || ((events || ack) && !validId(result.ruleId)) || (!result.ruleId.isEmpty() && !validId(result.ruleId))) return std::nullopt;
    return result;
}
transport::HttpResponse error(const transport::HttpRequest &context, int status, QString code, QString message)
{ return publicError(context,status,std::move(code),std::move(message)); }
transport::HttpResponse forbidden(const transport::HttpRequest &context)
{ return error(context,403,QStringLiteral("ALARM_ACCESS_DENIED"),QStringLiteral("无权访问该告警点范围")); }
transport::HttpResponse storageError(const transport::HttpRequest &context,const persistence::DbError &failure)
{
    if (failure.code == persistence::DbErrorCode::InvalidData && failure.diagnosticCode == u"ALARM_INHIBITION_INVALID")
        return error(context,400,QStringLiteral("ALARM_INHIBITION_INVALID"),QStringLiteral("规则依赖无效：来源须为同节点已启用的普通规则且绑定一致；请先解除依赖，再停用、改绑来源或配置链式组合/抑制"));
    switch (failure.code) {
    case persistence::DbErrorCode::NotFound: return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("工程、修订或告警不存在"));
    case persistence::DbErrorCode::Conflict: return error(context,409,QStringLiteral("ALARM_VERSION_CONFLICT"),QStringLiteral("工程、规则或发生实例已变化，请重新读取"));
    case persistence::DbErrorCode::InvalidData: return error(context,400,QStringLiteral("ALARM_INVALID"),QStringLiteral("告警规则或输入绑定无效"));
    case persistence::DbErrorCode::PermissionDenied: return forbidden(context);
    case persistence::DbErrorCode::CapacityExceeded: return error(context,413,QStringLiteral("ALARM_CAPACITY_EXCEEDED"),QStringLiteral("告警请求超过核对容量，请缩小边界范围"));
    case persistence::DbErrorCode::CommitResultUnknown: return error(context,503,QStringLiteral("ALARM_WRITE_RESULT_UNKNOWN"),QStringLiteral("保存或确认结果未知，请重新查询核验"));
    default: return unavailableResponse(context,failure.code == persistence::DbErrorCode::CapacityExceeded);
    }
}
bool validSession(const identity::CurrentSessionResult &session)
{
    return session.succeeded() && session.evaluatedAtUtc.isValid() && session.evaluatedAtUtc.timeSpec() == Qt::UTC
        && session.success->authorization.authzVersion > 0 && session.success->authorization.authzVersion == session.success->user.authzVersion
        && identity::SessionTokenService{}.evaluate(session.success->session,session.success->user,session.evaluatedAtUtc) == identity::SessionState::Active;
}
bool allowed(const ScopeReadAccess &scope, const identity::CurrentSessionResult &session, QStringView permission, const alarm::AlarmRule &rule, bool inherit = true)
{
    if (!validSession(session)) return false;
    for (const auto &binding : session.success->authorization.bindings) {
        const auto permits = [&](QStringView point) {
            if (permission == u"alarm.read")
                return scope.allows(session.success->user.userId, {binding}, permission,
                    rule.projectId, point, session.evaluatedAtUtc, inherit);
            // Existing writes stay exact and can refer to not-yet-published
            // draft points. The shared application fence protects their result.
            identity::ResourceContext resource; resource.projectId = rule.projectId;
            resource.scopeIds.insert(identity::ScopeType::Point, point.toString());
            return identity::AuthorizationEvaluator{}.allows(session.success->user.userId,
                {binding}, permission, resource, session.evaluatedAtUtc);
        };
        if (!permits(rule.pointId)) continue;
        bool complete = true;
        for (const auto &ref : alarm::alarmRuleReferences(rule))
            if (!permits(ref.pointId)) { complete = false; break; }
        if(rule.calculation)for(const auto &id:rule.calculation->dependencies)if(!permits(id)){complete=false;break;}
        if (complete) return true;
    }
    return false;
}
bool exportAllowed(const ScopeReadAccess &scope, const identity::CurrentSessionResult &session, const alarm::AlarmRule &rule)
{
    if (!validSession(session)) return false;
    for (const auto &binding : session.success->authorization.bindings) {
        auto single = session; single.success->authorization.bindings = {binding};
        if (allowed(scope,single,u"alarm.read",rule,false) && allowed(scope,single,u"alarm.export",rule,false)) return true;
    }
    return false;
}
// Every response containing an original v7 rule also exposes its condition
// reference. Enforce its complete scope even on historical/replay payloads.
bool allowedPayload(const ScopeReadAccess &scope, const identity::CurrentSessionResult &session, QStringView permission,
    const QJsonValue &value, bool exporting)
{
    if (value.isArray()) {
        for (const auto &item : value.toArray()) if (!allowedPayload(scope,session,permission,item,exporting)) return false;
    } else if (value.isObject()) {
        const auto object = value.toObject();
        if (object.contains("inhibition") || object["kind"]=="crossPoint" || object["schemaVersion"]==10&&object["sourceKind"]=="calculated") {
            alarm::AlarmRule rule;
            if (!alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact),&rule)
                || !(exporting ? exportAllowed(scope,session,rule) : allowed(scope,session,permission,rule))) return false;
        }
        for (auto it=object.begin();it!=object.end();++it)
            if (!allowedPayload(scope,session,permission,it.value(),exporting)) return false;
    }
    return true;
}
bool anyScope(const identity::CurrentSessionResult &session, QStringView permission, QStringView projectId)
{
    if (!validSession(session)) return false;
    QVector<identity::RoleBinding> bindings;
    for (const auto &binding : session.success->authorization.bindings) if (binding.projectId == projectId) bindings.append(binding);
    return identity::AuthorizationEvaluator{}.allowsInAnyScope(session.success->user.userId,bindings,permission,session.evaluatedAtUtc);
}
QJsonObject recordJson(const alarm::AlarmRuleRecord &record)
{
    return {{QStringLiteral("rule"),QJsonDocument::fromJson(alarm::encodeAlarmRule(record.rule)).object()},
        {QStringLiteral("enabled"),record.enabled},{QStringLiteral("rowVersion"),QString::number(record.rowVersion)}};
}
transport::HttpResponse json(QJsonObject object) { auto result=transport::HttpResponse::json(object);disableCaching(&result);return result; }
class MySqlBackend final : public IAlarmHttpBackend
{
public:
    std::unique_ptr<project::IProjectRepository> projects;
    std::unique_ptr<project::IProjectRevisionRepository> revisions;
    std::unique_ptr<alarm::IAlarmRuleRepository> ruleRepository;
    std::unique_ptr<alarm::IAlarmRuntimeRepository> runtime;
    std::unique_ptr<alarm::IAlarmRecoveryRepository> recovered;
    std::unique_ptr<alarm::IAlarmRecoveryAnchorRepository> anchorRepository;
    DbResult<std::optional<project::Project>> project(QStringView id) override { return projects->findById(id); }
    DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override { return revisions->findById(id); }
    DbResult<QList<alarm::AlarmRuleRecord>> rules(QStringView p,QStringView r) override { return ruleRepository->list(p,r); }
    DbResult<std::optional<alarm::AlarmRuleRecord>> rule(QStringView p,QStringView r,QStringView id) override { return ruleRepository->find(p,r,id); }
    DbResult<alarm::AlarmRuleSaveResult> saveDraft(const alarm::AlarmRuleRecord &record,quint64 expectedRule,quint64 expectedRevision) override { return ruleRepository->saveDraft(record,expectedRule,expectedRevision); }
    DbResult<std::optional<alarm::AlarmRuntimeRecord>> state(const alarm::AlarmRule &rule) override { return runtime->findState(rule); }
    DbResult<QVector<alarm::AlarmRuntimeRecord>> states(QStringView p,QStringView r) override { return runtime->listStates(p,r,alarm::MaximumAlarmRuntimeRules); }
    DbResult<QVector<alarm::AlarmTransitionRecord>> events(QStringView p,QStringView r,QStringView id,qsizetype limit,quint64 after) override { return runtime->listTransitions(p,r,id,limit,after); }
    DbResult<alarm::AlarmTransitionSnapshot> exportSnapshot(const alarm::AlarmTransitionQuery &query,
        const std::function<bool()> &authorize) override { return runtime->exportTransitions(query, authorize); }
    DbResult<alarm::AlarmTransitionPage> history(const alarm::AlarmTransitionQuery &query) override { return runtime->queryTransitions(query); }
    DbResult<QVector<alarm::AlarmRecoveryStoredRecord>> recovery(QStringView p,QStringView point,qsizetype limit,quint64 after) override { return recovered->query(p,point,limit,after); }
    DbResult<QVector<alarm::AlarmRecoveryAnchorView>> anchors(QStringView p,QStringView point,qsizetype limit,quint64 after) override
    { return anchorRepository ? anchorRepository->query(p,point,limit,after) : IAlarmHttpBackend::anchors(p,point,limit,after); }
    DbResult<std::optional<alarm::AlarmAnchorReplayReport>> replay(QStringView p,QStringView point,quint64 startOrdinal,quint64 endOrdinal) override
    {
        using Result=DbResult<std::optional<alarm::AlarmAnchorReplayReport>>;
        if(!anchorRepository)return IAlarmHttpBackend::replay(p,point,startOrdinal,endOrdinal);
        auto start=anchorRepository->find(p,point,startOrdinal);if(!start)return Result::failure(start.error());
        auto end=anchorRepository->find(p,point,endOrdinal);if(!end)return Result::failure(end.error());
        if(!start.value() || !end.value())return Result::success(std::nullopt);
        auto inputs=anchorRepository->replayInputs(*start.value(),*end.value());if(!inputs)return Result::failure(inputs.error());
        const auto now=QDateTime::currentDateTimeUtc();
        auto prepared=alarm::AlarmAnchorReplay::prepare(*start.value(),*end.value(),inputs.value(),
            {now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U});
        if(!prepared)return Result::failure(prepared.error());
        return Result::success(std::optional<alarm::AlarmAnchorReplayReport>{prepared.takeValue()});
    }
    DbResult<std::optional<alarm::AlarmCheckpointReplayReport>> checkpointReplay(QStringView p,QStringView point,quint64 startOrdinal,quint64 endOrdinal) override
    {
        using Result=DbResult<std::optional<alarm::AlarmCheckpointReplayReport>>;
        if(!anchorRepository)return IAlarmHttpBackend::checkpointReplay(p,point,startOrdinal,endOrdinal);
        auto start=anchorRepository->find(p,point,startOrdinal);if(!start)return Result::failure(start.error());
        auto end=anchorRepository->find(p,point,endOrdinal);if(!end)return Result::failure(end.error());
        if(!start.value() || !end.value())return Result::success(std::nullopt);
        auto startStates=anchorRepository->checkpoints(p,point,startOrdinal);if(!startStates)return Result::failure(startStates.error());
        auto endStates=anchorRepository->checkpoints(p,point,endOrdinal);if(!endStates)return Result::failure(endStates.error());
        auto inputs=anchorRepository->replayInputs(*start.value(),*end.value());if(!inputs)return Result::failure(inputs.error());
        const auto now=QDateTime::currentDateTimeUtc();
        auto prepared=alarm::AlarmCheckpointReplay::prepare(*start.value(),*end.value(),startStates.value(),endStates.value(),inputs.value(),
            {now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U});
        if(!prepared)return Result::failure(prepared.error());
        return Result::success(std::optional<alarm::AlarmCheckpointReplayReport>{prepared.takeValue()});
    }
};
} // namespace
AlarmHttpBackendFactory createMySqlAlarmHttpBackendFactory(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings=std::move(settings),secrets=std::move(secrets)]() -> std::unique_ptr<IAlarmHttpBackend> {
        if (!settings.enabled || !secrets) return nullptr;
        QString password;
        if (!settings.mysql.allowEmptyPassword) {const auto loaded=secrets->resolve(settings.mysql.passwordSecretRef);if(!loaded.succeeded())return nullptr;password=QString::fromUtf8(loaded.value->bytes());}
        struct PasswordWipe {QString &value;~PasswordWipe(){wipe(value);}} guard{password};
        persistence::mysql::MySqlProbeConfig config;
        config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;
        config.username=settings.mysql.username;config.connectOptions=settings.mysql.connectOptions;
        for(const auto &option:{QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=3"),QStringLiteral("MYSQL_OPT_READ_TIMEOUT=5"),QStringLiteral("MYSQL_OPT_WRITE_TIMEOUT=5")})
            if(!config.connectOptions.contains(option.section('=',0,0)))config.connectOptions+=QLatin1Char(';')+option;
        auto projects=persistence::mysql::MySqlProjectRepository::connect(config,password);if(!projects)return nullptr;
        auto revisions=persistence::mysql::MySqlProjectRevisionRepository::connect(config,password);if(!revisions)return nullptr;
        auto rules=persistence::mysql::MySqlAlarmRuleRepository::connect(config,password);if(!rules)return nullptr;
        auto runtime=persistence::mysql::MySqlAlarmRuntimeRepository::connect(config,password);if(!runtime)return nullptr;
        auto recovered=persistence::mysql::MySqlAlarmRecoveryRepository::connect(config,password);if(!recovered)return nullptr;
        auto anchors=persistence::mysql::MySqlAlarmRecoveryAnchorRepository::connect(config,password);
        auto result=std::make_unique<MySqlBackend>();result->projects=projects.takeValue();result->revisions=revisions.takeValue();result->ruleRepository=rules.takeValue();result->runtime=runtime.takeValue();result->recovered=recovered.takeValue();if(anchors)result->anchorRepository=anchors.takeValue();return result;
    };
}
AlarmHttpApi::AlarmHttpApi(identity::BoundedAuthenticationWorker &auth,AuthenticationHttpPolicy policy,AlarmHttpBackendFactory backend,AlarmAcknowledgementDispatcher acknowledge,AlarmRuntimeAvailability available, AlarmNodeConnection nodeConnection, AlarmInhibitionProvider inhibition, AlarmChannelState channelState)
    : m_auth(auth),m_policy(std::move(policy)),m_backend(std::move(backend)),m_acknowledge(std::move(acknowledge)),m_available(std::move(available)),m_nodeConnection(std::move(nodeConnection)),m_inhibition(std::move(inhibition)),m_channelState(std::move(channelState)) {m_pool.setMaxThreadCount(2);m_pool.setExpiryTimeout(-1);}
AlarmHttpApi::~AlarmHttpApi(){stop();}
void AlarmHttpApi::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;}
void AlarmHttpApi::stop(){{QMutexLocker lock(&m_mutex);m_stopping=true;}m_pool.waitForDone();}
qsizetype AlarmHttpApi::inFlight() const {QMutexLocker lock(&m_mutex);return m_inFlight;}
quint64 AlarmHttpApi::rejectedCount() const {QMutexLocker lock(&m_mutex);return m_rejected;}
QFuture<transport::HttpResponse> AlarmHttpApi::draft(const transport::HttpRequest &r){return handle(r,Operation::Draft);}
QFuture<transport::HttpResponse> AlarmHttpApi::saveDraft(const transport::HttpRequest &r){return handle(r,Operation::Save);}
QFuture<transport::HttpResponse> AlarmHttpApi::published(const transport::HttpRequest &r){return handle(r,Operation::Published);}
QFuture<transport::HttpResponse> AlarmHttpApi::states(const transport::HttpRequest &r){return handle(r,Operation::States);}
QFuture<transport::HttpResponse> AlarmHttpApi::events(const transport::HttpRequest &r){return handle(r,Operation::Events);}
QFuture<transport::HttpResponse> AlarmHttpApi::historySnapshotExport(const transport::HttpRequest &r){return handle(r,Operation::HistorySnapshotExport);}
QFuture<transport::HttpResponse> AlarmHttpApi::historyExport(const transport::HttpRequest &r){return handle(r,Operation::HistoryExport);}
QFuture<transport::HttpResponse> AlarmHttpApi::history(const transport::HttpRequest &r){return handle(r,Operation::History);}
QFuture<transport::HttpResponse> AlarmHttpApi::recovery(const transport::HttpRequest &r){return handle(r,Operation::Recovery);}
QFuture<transport::HttpResponse> AlarmHttpApi::anchors(const transport::HttpRequest &r){return handle(r,Operation::Anchors);}
QFuture<transport::HttpResponse> AlarmHttpApi::anchorReplay(const transport::HttpRequest &r){return handle(r,Operation::AnchorReplay);}
QFuture<transport::HttpResponse> AlarmHttpApi::checkpointReplay(const transport::HttpRequest &r){return handle(r,Operation::CheckpointReplay);}
QFuture<transport::HttpResponse> AlarmHttpApi::maintenance(const transport::HttpRequest &r){return handle(r,Operation::Maintenance);}
QFuture<transport::HttpResponse> AlarmHttpApi::shelve(const transport::HttpRequest &r){return handle(r,Operation::Shelve);}
QFuture<transport::HttpResponse> AlarmHttpApi::acknowledge(const transport::HttpRequest &r){return handle(r,Operation::Acknowledge);}
QFuture<transport::HttpResponse> AlarmHttpApi::handle(const transport::HttpRequest &request,Operation operation)
{
    const auto context=responseContext(request);
    const QString auditSource=request.peerAddress.isEmpty()?QStringLiteral("http.unknown"):
        QStringLiteral("http.peer:")+QString::fromLatin1(QCryptographicHash::hash(request.peerAddress.toUtf8(),QCryptographicHash::Sha256).toHex());
    const bool maintenance=operation==Operation::Maintenance,shelve=operation==Operation::Shelve||maintenance,save=operation==Operation::Save,ack=operation==Operation::Acknowledge || shelve,draft=operation==Operation::Draft || save,eventList=operation==Operation::Events,snapshotExport=operation==Operation::HistorySnapshotExport,exportHistory=operation==Operation::HistoryExport || snapshotExport,historyList=operation==Operation::History || exportHistory,recovery=operation==Operation::Recovery,anchors=operation==Operation::Anchors,checkpointReplay=operation==Operation::CheckpointReplay,replay=operation==Operation::AnchorReplay || checkpointReplay;
    if ((save || ack) && !originAllowed(request,m_policy)) return ready(error(context,403,QStringLiteral("AUTH_ORIGIN_REJECTED"),QStringLiteral("请求来源不受信任")));
    auto session=cookie(request,kSessionCookieName);
    if(session.state!=CookieState::Found || !canonicalToken(session.value)){wipe(session.value);auto response=error(context,401,QStringLiteral("AUTH_SESSION_INVALID"),QStringLiteral("登录会话无效或已过期"));addClearedCookies(&response);return ready(response);}
    if(save || ack){auto supplied=request.headers.value(QStringLiteral("x-csrf-token")).toLatin1();auto expected=csrfToken(session.value);const bool okay=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);if(!okay){wipe(session.value);return ready(error(context,403,QStringLiteral("AUTH_CSRF_REJECTED"),QStringLiteral("请求安全校验失败")));}}
    auto query=historyList?parseHistory(request):parse(request,draft,save,eventList,ack,recovery||anchors,replay,shelve,maintenance);if(!query || (snapshotExport && (query->historyQuery.afterOrdinal != 0 || query->historyQuery.limit != alarm::MaximumAlarmHistoryPageRows))){wipe(session.value);return ready(error(context,400,QStringLiteral("ALARM_INVALID"),QStringLiteral("告警请求参数无效")));}
    {QMutexLocker lock(&m_mutex);if(m_stopping || m_inFlight>=MaximumInFlight){++m_rejected;wipe(session.value);return ready(unavailableResponse(context,!m_stopping));}++m_inFlight;}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();QString token=QString::fromLatin1(session.value);wipe(session.value);
    m_pool.start(QRunnable::create([this,promise,context,auditSource,query=*query,operation,draft,save,ack,shelve,eventList,historyList,exportHistory,snapshotExport,recovery,anchors,replay,checkpointReplay,token=std::move(token)]()mutable{
        struct End{AlarmHttpApi*self;QString&token;~End(){wipe(token);QMutexLocker lock(&self->m_mutex);--self->m_inFlight;}}end{this,token};
        const auto execute=[&]() -> transport::HttpResponse {
            {QMutexLocker lock(&m_mutex);if(m_stopping)return unavailableResponse(context,false);}
            const auto current=[auth=&m_auth,token](){auto result=auth->submit(identity::CurrentSessionRequest{token,{},false});if(!result.accepted())return identity::CurrentSessionResult{};QDeadlineTimer timeout(20000);while(!result.result.isFinished()&&!timeout.hasExpired())QThread::msleep(2);return result.result.isFinished()?result.result.result():identity::CurrentSessionResult{};};
            const auto authError=[&](const identity::CurrentSessionResult &auth){if(auth.outcome==identity::CurrentSessionOutcome::InvalidSession){auto response=error(context,401,QStringLiteral("AUTH_SESSION_INVALID"),QStringLiteral("登录会话无效或已过期"));addClearedCookies(&response);return response;}return unavailableResponse(context,false);};
            auto authorization=current();if(!validSession(authorization))return authError(authorization);
            const QString permission=draft?QStringLiteral("rule.edit"):shelve?QStringLiteral("alarm.shelve"):ack?QStringLiteral("alarm.ack"):QStringLiteral("alarm.read");
            const auto canEditRules = [&] {
                for (const auto &binding : authorization.success->authorization.bindings) {
                    auto scoped = authorization;
                    scoped.success->authorization.bindings = {binding};
                    if (anyScope(scoped, u"rule.edit", query.projectId) && anyScope(scoped, u"project.edit", query.projectId)
                        && anyScope(scoped, u"workspace.engineering.enter", query.projectId)) return true;
                }
                return false;
            };
            const auto canReadRequest = [&] {
                return anyScope(authorization, permission, query.projectId)
                    || (operation == Operation::Published && canEditRules());
            };
            QVector<identity::ScopeGraphStamp> scopeStamps;
            if (!draft && !m_scopeAccess.capture(query.projectId, scopeStamps)) return forbidden(context);
            const auto guardedJson = [&](QJsonObject object) {
                if (!allowedPayload(m_scopeAccess,authorization,permission,object,exportHistory)) return forbidden(context);
                auto response = json(std::move(object));
                if (!m_scopeAccess.protect(response, authorization, scopeStamps)) return forbidden(context);
                return response;
            };
            const auto projectInhibition = [&](QJsonObject &object, const alarm::AlarmRule &rule) {
                if (rule.inhibition) object["inhibitionStatus"] = alarm::alarmInhibitionStatusName(
                    m_inhibition ? m_inhibition(rule) : alarm::AlarmInhibitionStatus::Unknown);
            };
            alarm::AlarmRule requestedPoint;requestedPoint.projectId=query.projectId;requestedPoint.pointId=query.pointId;
            if(!canReadRequest() || (save&&!allowed(m_scopeAccess,authorization,permission,query.record.rule)) || ((historyList||recovery||anchors||replay)&&!allowed(m_scopeAccess,authorization,permission,requestedPoint)))return forbidden(context);
            if(exportHistory && !exportAllowed(m_scopeAccess,authorization,requestedPoint))return forbidden(context);
            auto backend=m_backend?m_backend():nullptr;if(!backend)return unavailableResponse(context,false);
            auto project=backend->project(query.projectId);if(!project)return storageError(context,project.error());
            if(!project.value()||project.value()->projectId!=query.projectId||project.value()->status==project::ProjectStatus::Disabled)return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("工程不存在"));
            if(historyList){
                QJsonObject object;
                if (snapshotExport) {
                    const auto authorize = [&] {
                        { QMutexLocker lock(&m_mutex); if (m_stopping) return false; }
                        const auto latest = current();
                        return validSession(latest) && exportAllowed(m_scopeAccess,latest, requestedPoint);
                    };
                    auto snapshot = backend->exportSnapshot(query.historyQuery, authorize);
                    if (!snapshot) return storageError(context, snapshot.error());
                    object = alarm::encodeAlarmTransitionSnapshotJson(query.historyQuery, snapshot.value());
                } else {
                    auto page=backend->history(query.historyQuery);if(!page)return storageError(context,page.error());
                    object=alarm::encodeAlarmTransitionHistoryJson(query.historyQuery,page.value());
                }
                if(object.isEmpty())return unavailableResponse(context,false);
                auto enabled=backend->project(query.projectId);if(!enabled)return storageError(context,enabled.error());
                if(!enabled.value()||enabled.value()->projectId!=query.projectId||enabled.value()->status==project::ProjectStatus::Disabled)return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("工程不存在"));
                authorization=current();if(!validSession(authorization))return authError(authorization);
                if(!allowed(m_scopeAccess,authorization,permission,requestedPoint))return forbidden(context);
                if(exportHistory && !exportAllowed(m_scopeAccess,authorization,requestedPoint))return forbidden(context);
                auto response=guardedJson(std::move(object));
                if(exportHistory)response.headers.push_back({QByteArrayLiteral("Content-Disposition"),snapshotExport ? QByteArrayLiteral("attachment; filename=\"alarm-history-snapshot.json\"") : QByteArrayLiteral("attachment; filename=\"alarm-history-page.json\"")});
                return response;
            }
            if(replay){
                QJsonObject object;
                if(checkpointReplay){
                    auto report=backend->checkpointReplay(query.projectId,query.pointId,query.startOrdinal,query.endOrdinal);
                    if(!report)return storageError(context,report.error());
                    if(!report.value())return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("目标点的起止边界不存在"));
                    const auto &value=*report.value();
                    if(!alarm::validateAlarmCheckpointReplayReport(value) || value.start.anchor.identity.projectId!=query.projectId
                        || value.end.anchor.identity.projectId!=query.projectId || value.start.point.pointId!=query.pointId
                        || value.end.point.pointId!=query.pointId || value.start.ordinal!=query.startOrdinal || value.end.ordinal!=query.endOrdinal)
                        return unavailableResponse(context,false);
                    object=alarm::encodeAlarmCheckpointReplayReportJson(value);
                }else{
                    auto report=backend->replay(query.projectId,query.pointId,query.startOrdinal,query.endOrdinal);
                    if(!report)return storageError(context,report.error());
                    if(!report.value())return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("目标点的起止边界不存在"));
                    const auto &value=*report.value();
                    if(!alarm::validateAlarmAnchorReplayReport(value) || value.start.anchor.identity.projectId!=query.projectId
                        || value.end.anchor.identity.projectId!=query.projectId || value.start.point.pointId!=query.pointId
                        || value.end.point.pointId!=query.pointId || value.start.ordinal!=query.startOrdinal || value.end.ordinal!=query.endOrdinal)
                        return unavailableResponse(context,false);
                    object=alarm::encodeAlarmAnchorReplayReportJson(value);
                }
                if(object.isEmpty())return unavailableResponse(context,false);
                if(QJsonDocument(object).toJson(QJsonDocument::Compact).size()>alarm::AlarmAnchorReplay::MaximumReportBytes)
                    return storageError(context,{persistence::DbErrorCode::CapacityExceeded,{},{},false});
                auto enabled=backend->project(query.projectId);if(!enabled)return storageError(context,enabled.error());
                if(!enabled.value()||enabled.value()->projectId!=query.projectId||enabled.value()->status==project::ProjectStatus::Disabled)
                    return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("工程不存在"));
                authorization=current();if(!validSession(authorization))return authError(authorization);
                if(!allowed(m_scopeAccess,authorization,permission,requestedPoint))return forbidden(context);
                return guardedJson(std::move(object));
            }
            if(anchors){
                auto rows=backend->anchors(query.projectId,query.pointId,query.limit,query.afterOrdinal);
                if(!rows)return storageError(context,rows.error());
                if(rows.value().size()>query.limit)return unavailableResponse(context,false);
                QJsonArray records;quint64 previous=query.afterOrdinal;QSet<QString>ids;
                for(const auto &row:rows.value()){
                    if(row.ordinal<=previous || !alarm::validateAlarmRecoveryAnchorView(row)
                        || row.anchor.identity.projectId!=query.projectId || row.point.pointId!=query.pointId
                        || ids.contains(row.anchor.anchorId))return unavailableResponse(context,false);
                    previous=row.ordinal;ids.insert(row.anchor.anchorId);
                    records.append(alarm::encodeAlarmRecoveryAnchorViewJson(row));
                }
                auto enabled=backend->project(query.projectId);if(!enabled)return storageError(context,enabled.error());
                if(!enabled.value()||enabled.value()->projectId!=query.projectId||enabled.value()->status==project::ProjectStatus::Disabled)
                    return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("工程不存在"));
                authorization=current();if(!validSession(authorization))return authError(authorization);
                if(!allowed(m_scopeAccess,authorization,permission,requestedPoint))return forbidden(context);
                return guardedJson({{QStringLiteral("schemaVersion"),1},{QStringLiteral("projectId"),query.projectId},
                    {QStringLiteral("pointId"),query.pointId},{QStringLiteral("complete"),false},
                    {QStringLiteral("anchors"),records},{QStringLiteral("nextAfterOrdinal"),
                        rows.value().size()==query.limit?QJsonValue(QString::number(previous)):QJsonValue(QJsonValue::Null)}});
            }
            if(recovery){
                auto rows=backend->recovery(query.projectId,query.pointId,query.limit,query.afterOrdinal);
                if(!rows)return storageError(context,rows.error());
                if(rows.value().size()>query.limit)return unavailableResponse(context,false);
                QJsonArray records;quint64 previous=query.afterOrdinal;QSet<QString>ids;
                for(const auto &row:rows.value()){
                    if(row.ordinal<=previous || !alarm::validateAlarmRecoveryRecord(row.record)
                        || row.record.stream.projectId!=query.projectId || row.record.pointId!=query.pointId
                        || row.record.complete || ids.contains(row.record.recordId))return unavailableResponse(context,false);
                    previous=row.ordinal;ids.insert(row.record.recordId);
                    records.append(QJsonObject{{QStringLiteral("ordinal"),QString::number(row.ordinal)},
                        {QStringLiteral("record"),alarm::encodeAlarmRecoveryRecordJson(row.record)}});
                }
                auto enabled=backend->project(query.projectId);if(!enabled)return storageError(context,enabled.error());
                if(!enabled.value()||enabled.value()->projectId!=query.projectId||enabled.value()->status==project::ProjectStatus::Disabled)
                    return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("工程不存在"));
                authorization=current();if(!validSession(authorization))return authError(authorization);
                if(!allowed(m_scopeAccess,authorization,permission,requestedPoint))return forbidden(context);
                return guardedJson({{QStringLiteral("schemaVersion"),1},{QStringLiteral("projectId"),query.projectId},
                    {QStringLiteral("pointId"),query.pointId},{QStringLiteral("complete"),false},
                    {QStringLiteral("records"),records},{QStringLiteral("nextAfterOrdinal"),
                        rows.value().size()==query.limit?QJsonValue(QString::number(previous)):QJsonValue(QJsonValue::Null)}});
            }
            if(operation==Operation::Published && !query.ruleId.isEmpty())
                return error(context,400,QStringLiteral("ALARM_INVALID"),QStringLiteral("已发布规则查询参数无效"));
            if(!draft){if(project.value()->status!=project::ProjectStatus::Active||project.value()->activeRevisionId.isEmpty())return error(context,404,QStringLiteral("ALARM_NOT_PUBLISHED"),QStringLiteral("工程尚无已发布规则"));query.revisionId=project.value()->activeRevisionId;}
            auto revision=backend->revision(query.revisionId);if(!revision)return storageError(context,revision.error());
            if(!revision.value()||revision.value()->revisionId!=query.revisionId||revision.value()->projectId!=query.projectId)return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("告警修订不存在"));
            if(revision.value()->status!=(draft?project::ProjectRevisionStatus::Draft:project::ProjectRevisionStatus::Published)||(draft&&revision.value()->basedOnRevisionId!=project.value()->activeRevisionId))return error(context,409,QStringLiteral("ALARM_VERSION_CONFLICT"),QStringLiteral("工程修订已变化，请重新读取"));
            const auto verifyBaseline=[&]() -> std::optional<transport::HttpResponse>{auto p=backend->project(query.projectId);if(!p)return storageError(context,p.error());auto r=backend->revision(query.revisionId);if(!r)return storageError(context,r.error());if(!p.value()||!r.value()||p.value()->projectId!=query.projectId||p.value()->status!=project.value()->status||p.value()->activeRevisionId!=project.value()->activeRevisionId||r.value()->projectId!=query.projectId||r.value()->status!=revision.value()->status||r.value()->rowVersion!=revision.value()->rowVersion)return error(context,409,QStringLiteral("ALARM_VERSION_CONFLICT"),QStringLiteral("工程或草稿版本已变化，请重新读取"));return std::nullopt;};
            const auto recordValid=[&](const alarm::AlarmRule &rule){return alarm::validateAlarmRule(rule)&&rule.projectId==query.projectId&&rule.configRevision==query.revisionId;};
            if(save){if(query.expectedRule){auto previous=backend->rule(query.projectId,query.revisionId,query.ruleId);if(!previous)return storageError(context,previous.error());if(!previous.value()||!allowed(m_scopeAccess,authorization,permission,previous.value()->rule))return forbidden(context);}if(revision.value()->rowVersion!=query.expectedRevision)return error(context,409,QStringLiteral("ALARM_VERSION_CONFLICT"),QStringLiteral("草稿版本已变化，请重新读取"));authorization=current();if(!validSession(authorization))return authError(authorization);if(!allowed(m_scopeAccess,authorization,permission,query.record.rule))return forbidden(context);auto stored=backend->saveDraft(query.record,query.expectedRule,query.expectedRevision);if(!stored)return storageError(context,stored.error());if(!alarm::validateAlarmRuleRecord(stored.value().record)||alarm::encodeAlarmRule(stored.value().record.rule)!=alarm::encodeAlarmRule(query.record.rule)||stored.value().record.enabled!=query.record.enabled||stored.value().record.rowVersion!=query.expectedRule+1||stored.value().revisionRowVersion!=query.expectedRevision+1)return unavailableResponse(context,false);return guardedJson({{QStringLiteral("schemaVersion"),1},{QStringLiteral("projectId"),query.projectId},{QStringLiteral("revisionId"),query.revisionId},{QStringLiteral("revisionRowVersion"),QString::number(stored.value().revisionRowVersion)},{QStringLiteral("record"),recordJson(stored.value().record)}});}
            if (draft || operation == Operation::Published) {
                auto rows = backend->rules(query.projectId, query.revisionId);
                if (!rows) return storageError(context, rows.error());
                if (rows.value().size() > alarm::MaximumRevisionAlarmRules) return unavailableResponse(context, false);
                QList<alarm::AlarmRuleRecord> visible;
                QSet<QString> ids;
                for (const auto &record : rows.value()) {
                    if (!alarm::validateAlarmRuleRecord(record) || !recordValid(record.rule) || ids.contains(record.rule.ruleId))
                        return unavailableResponse(context, false);
                    ids.insert(record.rule.ruleId);
                    if (allowed(m_scopeAccess, authorization, permission, record.rule)) visible.append(record);
                }
                if (auto failure = verifyBaseline()) return *failure;
                authorization = current();
                if (!validSession(authorization)) return authError(authorization);
                if (!canReadRequest()) return forbidden(context);
                QJsonArray array;
                for (const auto &record : visible) {
                    if (!allowed(m_scopeAccess, authorization, permission, record.rule)) return forbidden(context);
                    array.append(recordJson(record));
                }
                QJsonObject response{{"schemaVersion", 1}, {"projectId", query.projectId}, {"revisionId", query.revisionId},
                    {"revisionRowVersion", QString::number(revision.value()->rowVersion)}, {"rules", array}};
                if (!draft) response.insert("canEdit", canEditRules());
                return guardedJson(response);
            }
            auto responseBase=QJsonObject{{QStringLiteral("schemaVersion"),1},{QStringLiteral("projectId"),query.projectId},{QStringLiteral("configRevision"),query.revisionId}};
            if(eventList||ack||!query.ruleId.isEmpty()){
                auto selected=backend->rule(query.projectId,query.revisionId,query.ruleId);if(!selected)return storageError(context,selected.error());if(!selected.value()||!recordValid(selected.value()->rule)||selected.value()->rule.ruleId!=query.ruleId)return error(context,404,QStringLiteral("ALARM_NOT_FOUND"),QStringLiteral("当前修订中没有该规则"));const auto selectedRule=selected.value()->rule;
                if(!allowed(m_scopeAccess,authorization,permission,selectedRule))return forbidden(context);
                if(ack){if(!m_acknowledge)return unavailableResponse(context,false);auto stored=backend->state(selectedRule);if(!stored)return storageError(context,stored.error());if(!stored.value()||!alarm::validateAlarmRuntimeRecord(*stored.value())||alarm::alarmRuleFingerprint(stored.value()->rule)!=alarm::alarmRuleFingerprint(selectedRule)||(!query.ruleScope&&stored.value()->state.occurrenceId!=query.occurrenceId))return error(context,409,QStringLiteral("ALARM_VERSION_CONFLICT"),QStringLiteral("发生实例已变化，请重新查询"));authorization=current();if(!validSession(authorization))return authError(authorization);if(!allowed(m_scopeAccess,authorization,permission,selectedRule))return forbidden(context);if(auto failure=verifyBaseline())return *failure;const auto now=QDateTime::currentDateTimeUtc();alarm::AlarmAcknowledgement acknowledgement{query.occurrenceId,authorization.success->user.userId,query.acknowledgementId,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U}};acknowledgement.auditContext.requestId=context.requestId;acknowledgement.auditContext.sourceId=auditSource;acknowledgement.auditContext.sessionId=authorization.success->session.sessionId;acknowledgement.auditContext.authzVersion=authorization.success->user.authzVersion;
                    if(shelve&&query.durationSeconds>0&&(!m_available||!m_available(selectedRule)))return error(context,409,QStringLiteral("ALARM_SOURCE_NOT_CURRENT"),QStringLiteral("告警来源尚未同步，不能新建搁置"));
                    if(shelve){acknowledgement.shelving=alarm::AlarmShelving{query.occurrenceId,query.acknowledgementId,acknowledgement.operatorId,query.reason,
                        acknowledgement.time,{acknowledgement.time.seconds+qint64(query.durationSeconds),acknowledgement.time.nanos},acknowledgement.auditContext,query.ruleScope};}
                    auto latestAuthorization=[current,selectedRule,permission,access=m_scopeAccess,scopeStamps](){const auto session=current();return access.current(scopeStamps)&&allowed(access,session,permission,selectedRule);};
                    auto completion=m_acknowledge(selectedRule,acknowledgement,query.expectedState,std::move(latestAuthorization));if(!completion.isValid())return unavailableResponse(context,false);QDeadlineTimer timeout(20000);while(!completion.isFinished()&&!timeout.hasExpired())QThread::msleep(2);if(!completion.isFinished())return error(context,503,QStringLiteral("ALARM_WRITE_RESULT_UNKNOWN"),QStringLiteral("确认结果尚未完成，请重新查询核验"));auto result=completion.result();if(!result)return storageError(context,result.error());if(!alarm::validateAlarmRuntimeRecord(result.value())||alarm::alarmRuleFingerprint(result.value().rule)!=alarm::alarmRuleFingerprint(selectedRule)||(!query.ruleScope&&result.value().state.occurrenceId!=query.occurrenceId)||(!shelve&&!result.value().state.acknowledged)||(shelve&&(!result.value().state.shelving||result.value().state.shelving->operationId!=query.acknowledgementId||result.value().state.shelving->ruleScope!=query.ruleScope)))return unavailableResponse(context,false);authorization=current();if(!validSession(authorization))return authError(authorization);if(!allowed(m_scopeAccess,authorization,permission,selectedRule))return forbidden(context);if(auto failure=verifyBaseline())return *failure;const auto &record=result.value();auto publicRecord=alarm::encodeAlarmStateJson(record);projectInhibition(publicRecord,record.rule);if(record.state.shelving){auto state=publicRecord["state"].toObject();const auto now=QDateTime::currentDateTimeUtc();state["shelvingActive"]=alarm::alarmShelvingActive(*record.state.shelving,record.state.occurrenceId,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U});publicRecord["state"]=state;}if(!m_available||!m_available(record.rule)){auto state=publicRecord.value(QStringLiteral("state")).toObject();state.insert(QStringLiteral("synchronized"),false);state.insert(QStringLiteral("indeterminate"),true);if(!record.rule.calculation){state.insert(QStringLiteral("pendingActive"),QJsonValue(QJsonValue::Null));state.insert(QStringLiteral("pendingSince"),QJsonValue(QJsonValue::Null));}publicRecord.insert(QStringLiteral("state"),state);}responseBase.insert(QStringLiteral("record"),publicRecord);return guardedJson(responseBase);}
                if(eventList){auto rows=backend->events(query.projectId,query.revisionId,query.ruleId,query.limit,query.afterOrdinal);if(!rows)return storageError(context,rows.error());if(rows.value().size()>query.limit)return unavailableResponse(context,false);QJsonArray array;quint64 previous=query.afterOrdinal;for(const auto &row:rows.value()){if(!recordValid(row.rule)||alarm::alarmRuleFingerprint(row.rule)!=alarm::alarmRuleFingerprint(selectedRule)||row.ordinal<=previous||!alarm::validateAlarmTransition(row.rule,row.transition))return unavailableResponse(context,false);previous=row.ordinal;array.append(alarm::encodeAlarmTransitionJson(row));}if(auto failure=verifyBaseline())return *failure;authorization=current();if(!validSession(authorization))return authError(authorization);if(!allowed(m_scopeAccess,authorization,permission,selectedRule))return forbidden(context);responseBase.insert(QStringLiteral("events"),array);responseBase.insert(QStringLiteral("nextAfterOrdinal"),rows.value().size()==query.limit?QJsonValue(QString::number(previous)):QJsonValue(QJsonValue::Null));return guardedJson(responseBase);}
            }
            auto rows=backend->states(query.projectId,query.revisionId);if(!rows)return storageError(context,rows.error());if(rows.value().size()>alarm::MaximumAlarmRuntimeRules)return unavailableResponse(context,false);QVector<alarm::AlarmRuntimeRecord> visible;QSet<QString> ids;for(const auto &record:rows.value()){if(!recordValid(record.rule)||!alarm::validateAlarmRuntimeRecord(record)||ids.contains(record.rule.ruleId))return unavailableResponse(context,false);ids.insert(record.rule.ruleId);if((query.ruleId.isEmpty()||record.rule.ruleId==query.ruleId)&&allowed(m_scopeAccess,authorization,permission,record.rule))visible.append(record);}if(auto failure=verifyBaseline())return *failure;authorization=current();if(!validSession(authorization))return authError(authorization);if(!anyScope(authorization,permission,query.projectId))return forbidden(context);QJsonArray array;for(auto &record:visible){if(!allowed(m_scopeAccess,authorization,permission,record.rule))return forbidden(context);auto publicRecord=alarm::encodeAlarmStateJson(record);projectInhibition(publicRecord,record.rule);if(record.state.shelving){auto state=publicRecord["state"].toObject();const auto now=QDateTime::currentDateTimeUtc();state["shelvingActive"]=alarm::alarmShelvingActive(*record.state.shelving,record.state.occurrenceId,{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U});publicRecord["state"]=state;}if(!m_available||!m_available(record.rule)){auto state=publicRecord.value(QStringLiteral("state")).toObject();state.insert(QStringLiteral("synchronized"),false);state.insert(QStringLiteral("indeterminate"),true);if(!record.rule.calculation){state.insert(QStringLiteral("pendingActive"),QJsonValue(QJsonValue::Null));state.insert(QStringLiteral("pendingSince"),QJsonValue(QJsonValue::Null));}publicRecord.insert(QStringLiteral("state"),state);}if(!record.rule.calculation){publicRecord.insert(QStringLiteral("nodeConnection"),(m_nodeConnection?m_nodeConnection(record.rule):ForwardNodeConnectionObservation{}).json());publicRecord.insert(QStringLiteral("channelState"),m_channelState?m_channelState(record.rule):ForwardChannelStateMonitor::unknown());}array.append(publicRecord);}responseBase.insert(QStringLiteral("states"),array);return guardedJson(responseBase);
        };
        try{promise->addResult(execute());}catch(...){promise->addResult(unavailableResponse(context,false));}promise->finish();
    }));return future;
}
} // namespace powercommscada::app
